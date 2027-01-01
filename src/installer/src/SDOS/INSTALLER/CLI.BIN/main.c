/* The installer in text mode. The work itself is in src/installer/src/engine. */
#include "../../../engine/engine.h"

#define SHOWN 16U

static const struct KernelApi* api;
static struct Installer in;
static struct StorageRequest disks[SHOWN];

static void say(const char* text) { api->print(text); }
static void say_number(u32 n) {
    char text[12]; u32 at = sizeof(text) - 1U;
    text[at] = 0;
    do { text[--at] = (char)('0' + n % 10U); n /= 10U; } while (n);
    say(text + at);
}
/* Names from a disk: only what the screen can show. */
static void say_name(const char* text, u32 size) {
    for (u32 i = 0; i < size && text[i]; i++) api->put_char(text[i] >= ' ' && text[i] <= '~' ? text[i] : '?');
}
static void say_size(unsigned long long sectors) {
    u32 mib = (u32)(sectors >> 11);
    if (mib >= 10240U) { say_number(mib / 1024U); say(" GiB"); }
    else { say_number(mib); say(" MiB"); }
}
static int same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

/* One line from the keyboard. */
static void ask(char* line, u32 size) {
    u32 n = 0;
    for (;;) {
        char c = api->read_char();
        if (c == '\n' || c == '\r') break;
        if (c == '\b' || c == 127) { if (n) { n--; say("\b \b"); } continue; }
        if (c < ' ' || c > '~' || n + 1U >= size) continue;
        line[n++] = c; api->put_char(c);
    }
    line[n] = 0; say("\n");
}
/* The number in a line, or 0xffffffff. */
static u32 number(const char* line) {
    u32 n = 0;
    if (!*line) return 0xffffffffU;
    for (; *line; line++) { if (*line < '0' || *line > '9' || n > 99999999U) return 0xffffffffU; n = n * 10U + (u32)(*line - '0'); }
    return n;
}
static void progress(void* context, const char* what, u32 percent) {
    static const char* last;
    (void)context;
    if (what != last && last) say("\n");
    last = what;
    say("\r  "); say(what); say(" "); say_number(percent); say("%   ");
}

static u32 show_disks(void) {
    u32 count = 0;
    say("\nDisks in this computer:\n\n");
    for (; count < SHOWN; count++) {
        struct StorageRequest* r = &disks[count]; u32 parts = 0;
        *r = (struct StorageRequest){.size = sizeof(*r), .index = count};
        if (api->storage_control(STORAGE_DISKS, r, sizeof(*r))) break;
        const struct StorageDiskInfo* d = &r->info.disk; const char* no = install_refused(&in, d);
        say("  "); say_number(count + 1U); say(")  "); say_name(d->name, sizeof(d->name)); say(", "); say_size(d->sectors);
        if (no) { say("   - not possible: "); say(no); say("\n"); continue; }
        for (u32 i = 0; i < 256U; i++) {
            struct StorageRequest p = {.size = sizeof(p), .index = i};
            if (api->storage_control(STORAGE_PARTITIONS, &p, sizeof(p))) break;
            if (p.info.partition.disk_id == d->id) parts++;
        }
        say("\n      now: ");
        if (!parts) say("no partitions");
        else { say_number(parts); say(parts == 1U ? " partition" : " partitions"); }
        for (u32 i = 0; i < 64U; i++) {
            struct StorageRequest v = {.size = sizeof(v), .index = i};
            if (api->storage_control(STORAGE_VOLUMES, &v, sizeof(v))) break;
            if (v.info.volume.disk_id != d->id) continue;
            say(", "); say_name(v.info.volume.filesystem, sizeof(v.info.volume.filesystem));
            say(" \""); say_name(v.info.volume.label, 24); say("\"");
        }
        say("\n");
    }
    return count;
}
/* MiB for the system partition. */
static u32 ask_size(const struct StorageDiskInfo* disk) {
    char line[16]; u32 most = install_system_most(&in, disk), usual = in.system_usual < most ? in.system_usual : most;
    for (;;) {
        say("\nMiB for the system partition, "); say_number(in.system_least); say(" to "); say_number(most);
        say(" (only Enter: "); say_number(usual); say("): ");
        ask(line, sizeof(line));
        u32 size = *line ? number(line) : usual;
        if (size >= in.system_least && size <= most) return size;
    }
}

static int yes(const char* question, int usual) {
    char line[8];
    for (;;) {
        say(question); say(usual ? " (Y/n): " : " (y/N): "); ask(line, sizeof(line));
        if (!*line) return usual;
        if (same(line, "y") || same(line, "Y")) return 1;
        if (same(line, "n") || same(line, "N")) return 0;
    }
}
/* One line that is not shown. */
static void ask_secret(const char* question, char* line, u32 size) {
    u32 n = 0;
    say(question);
    for (;;) {
        char c = api->read_char();
        if (c == '\n' || c == '\r') break;
        if (c == '\b' || c == 127) { if (n) { n--; say("\b \b"); } continue; }
        if (c < ' ' || c > '~' || n + 1U >= size) continue;
        line[n++] = c; say("*");
    }
    line[n] = 0; say("\n");
}
static void ask_data(struct InstallData* data) {
    char line[8];
    say("\nThe data partition is SDFS with a journal. Enter keeps that, O changes it: ");
    ask(line, sizeof(line));
    if (!same(line, "o") && !same(line, "O")) return;
    say("\nFAT32 is not recommended: it has no journal, and no file can be over 4 GiB.\n");
    data->fat32 = yes("FAT32 instead of SDFS?", 0);
    if (data->fat32) { data->journal = 0; return; }
    say("Without a journal a power cut can destroy data.\n");
    data->journal = yes("Journaled?", 1);
    data->compress = yes("Compressed?", 0);
    say("An encrypted partition is written completely once, which takes long, and SDOS asks for\nits password at every start.\n");
    while ((data->encrypt = yes("Encrypted?", 0)) != 0) {
        static char again[INSTALL_PASSWORD_MOST + 1U];
        const char* no = install_no_encryption();
        if (!no) {
            ask_secret("Password: ", data->password, sizeof(data->password)); ask_secret("Once more: ", again, sizeof(again));
            no = install_bad_password(data->password);
            if (!no && !same(data->password, again)) no = "The two passwords are not the same.";
            for (u32 i = 0; i < sizeof(again); i++) again[i] = 0;
        }
        if (!no) break;
        say(no); say("\n");
    }
}

static void not_installed(const char* then) { say("\n\nNOT INSTALLED: "); say(in.trouble); say("\n"); say(then); say("\n"); }
void app_main(const struct KernelApi* table) {
    char line[16];
    api = table;
    api->clear();
    say("SDOS INSTALLER\n==============\n\nThis puts SDOS on a disk of this computer and ERASES everything on it.\n\n");
    if (install_open(&in, api, progress, 0)) {
        say("\n\n"); say(in.trouble); say("\nThis is not a usable installer medium. Press Enter: ");
        install_close(&in); ask(line, sizeof(line));
        return;
    }
    for (;;) {
        say("\n");
        u32 count = show_disks();
        say("\nNumber of the disk for SDOS, R to look again, or Q to go back: ");
        ask(line, sizeof(line));
        if (same(line, "q") || same(line, "Q")) break;
        u32 choice = number(line);
        if (!choice || choice > count) continue;
        const struct StorageDiskInfo info = disks[choice - 1U].info.disk;
        const char* no = install_refused(&in, &info);
        if (no) { say("SDOS cannot be installed there: "); say(no); say(".\n"); continue; }
        struct InstallPlan plan;
        install_whole_disk(&info, disks[choice - 1U].flags, ask_size(&info), &plan);
        ask_data(&plan.data);
        say("\nDisk "); say_number(choice); say(" ("); say_name(info.name, sizeof(info.name)); say(", "); say_size(info.sectors);
        say(") will have\n  SYSTEM  "); say_size(plan.system_sectors); say(", FAT32\n  DATA    "); say_size(plan.data_sectors);
        say(plan.data.fat32 ? ", FAT32" : plan.data.journal ? ", SDFS" : ", SDFS without a journal");
        if (plan.data.compress) say(", compressed");
        if (plan.data.encrypt) say(", encrypted");
        say("\nEverything on it WILL BE ERASED, other systems too.\nType ERASE in capital letters to go on, anything else to go back: ");
        ask(line, sizeof(line));
        if (!same(line, "ERASE")) { say("Nothing was changed.\n"); continue; }
        say("\nInstalling...\n");
        if (install_run(&in, &plan)) {
            not_installed(in.touched ? "The disk is erased and cannot start. You can try again." : "Nothing was changed on the disk.");
            continue;
        }
        say("\n\nSDOS is installed.\n\nTake the installer medium out and press Enter to restart: ");
        ask(line, sizeof(line));
        api->power_reboot();
        break;
    }
    install_close(&in);
}
