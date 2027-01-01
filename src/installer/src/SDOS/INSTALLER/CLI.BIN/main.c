/* The installer in text mode. The work itself is in src/installer/src/engine. */
#include "../../../engine/engine.h"
#include "storage_view.h"

#define SHOWN 16U

static const struct KernelApi* api;
static struct Installer in;
static struct StorageRequest disks[SHOWN];
static struct Layout layout;
static struct InstallPlan plan;
#define GRUBS 8U
static struct Grub grubs[GRUBS];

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
    say("An encrypted partition is written completely once, which takes long, and SDOS\nasks for its password at every start.\n");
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

/* --- partitions */

static const char* use_of(u32 n) {
    return n == layout.system ? "  = SYSTEM, WILL BE ERASED" : n == layout.data ? "  = DATA, WILL BE ERASED" : layout.format[n] ? "  = empty FAT32, WILL BE ERASED" : layout.fresh ? "  new" : "";
}
static void show_parts(void) {
    struct LayoutRow r;
    say("\nPartitions ("); say(layout.table.kind == TABLE_GPT ? "GPT" : layout.table.kind == TABLE_MBR ? "MBR" : "no table"); say("):\n\n");
    for (u32 i = 0; layout_row(&layout, i, &r); i++) {
        say("  "); if (r.number) { say_number(r.number); say(")  "); } else say("    ");
        say_size(r.sectors); say("  "); say(r.text); if (r.number) say(use_of(r.number));
        say("\n");
    }
}
/* A new partition at the beginning of the first free space that is large enough; mib 0: all of the largest. */
static const char* new_part(u32 mib) {
    struct LayoutRow r, best = {0}; u32 n;
    for (u32 i = 0; layout_row(&layout, i, &r); i++) {
        if (r.number || r.sectors / MIB < (mib ? mib : 1U)) continue;
        if (!best.sectors || (!mib && r.sectors > best.sectors)) best = r;
    }
    return best.sectors ? layout_add(&in, &layout, best.first, mib ? mib : best.sectors / MIB, &n) : "There is not enough free space.";
}
static const char* change(char letter, u32 n) {
    struct LayoutRow r; const char* no;
    if (letter == 'g' || letter == 'm') return layout_new(&in, &layout, letter == 'g' ? TABLE_GPT : TABLE_MBR);
    if (letter == 'n') return new_part(n == 0xffffffffU ? 0 : n);
    if (!layout_find(&layout, n, &r)) return "There is no such partition.";
    no = letter == 's' ? layout_no_system(&in, &r) : letter == 'd' ? layout_no_data(&in, &r) : letter == 'f' ? layout_no_format(&r) : letter == 'x' ? 0 : "What?";
    if (no) return no;
    if (letter == 'x') { layout_remove(&layout, n); return 0; }
    if (layout.system == n) layout.system = 0;
    if (layout.data == n) layout.data = 0;
    layout.format[n] = letter == 'f' ? !layout.format[n] : 0;
    if (letter == 's') layout.system = n;
    if (letter == 'd') layout.data = n;
    return 0;
}
/* MiB, or what it is now. What does not change keeps its exact sector. */
static unsigned long long ask_mib(const char* question, u32 least, u32 most, u32 now) {
    char line[16]; u32 n;
    do {
        say(question); say_number(least); say(" to "); say_number(most); say(" (only Enter: "); say_number(now / MIB); say("): "); ask(line, sizeof(line));
        n = *line ? number(line) : now / MIB;
    } while ((n < least || n > most) && n != now / MIB);
    return n == now / MIB ? now : (unsigned long long)n * MIB;
}
static const char* place(u32 n) {
    struct LayoutRow r; unsigned long long from, to, first, sectors; char line[8];
    if (!layout_find(&layout, n, &r)) return "There is no such partition.";
    const char* no = layout_no_place(&layout, &r); if (no) return no;
    layout_room(&layout, &r, &from, &to);
    say("\nPartition "); say_number(n); say(" can be between MiB "); say_number((u32)(from / MIB)); say(" and "); say_number((u32)(to / MIB)); say(".\n");
    first = ask_mib("New start in MiB, ", (u32)(from / MIB), (u32)((to - 1U) / MIB), r.first);
    sectors = ask_mib("New size in MiB, ", 1, (u32)((to - first) / MIB), r.sectors);
    if (first == r.first && sectors == r.sectors) return "It is like that already.";
    if (first < from || first + sectors > to) return "There is no room for it at that place.";
    say("\n"); diskui_place_warning(api);
    say("This happens now, not after the last question.\nType MOVE in capital letters to go on, anything else to go back: ");
    ask(line, sizeof(line));
    if (!same(line, "MOVE")) return "Nothing was changed.";
    no = layout_place(&in, &layout, &r, first, sectors); say("\n");
    return no ? no : "The partition was changed.";
}
/* 1: the layout is complete. */
static int choose_parts(const struct StorageDiskInfo* disk, u32 generation) {
    char line[16]; const char* no = layout_read(&in, &layout, disk, generation);
    if (no) { say("\n"); say(no); say("\n"); }
    for (;;) {
        show_parts();
        say("\nS 1  partition 1 becomes SYSTEM     F 1    gets an empty FAT32\nD 1  partition 1 becomes DATA       X 1    is deleted\n"
            "G    new GPT, erases the disk       N 500  new partition of 500 MiB\nM    new MBR, erases the disk       N      new partition, all that is free\n"
            "C 1  is moved or gets another size, with the files in it: at once\n"
            "Everything else is written only after the last question.\nLetter and number, only Enter to go on, or Q to go back: ");
        ask(line, sizeof(line));
        if (!*line) { no = layout_trouble(&in, &layout); if (!no) return 1; }
        else {
            char letter = (char)(*line | 32); u32 at = 1; while (line[at] == ' ') at++;
            if (letter == 'q') return 0;
            no = letter == 'c' ? place(number(line + at)) : change(letter, number(line + at));
        }
        if (no) { say("\n"); say(no); say("\n"); }
    }
}
static int choose_whole(const struct StorageDiskInfo* disk, u32 generation, int mbr) {
    const char* no; (void)layout_read(&in, &layout, disk, generation);      /* what it says about the old table does not matter */
    no = layout_whole(&in, &layout, mbr || disk->sectors > 0x100000000ULL ? TABLE_MBR : TABLE_GPT, ask_size(disk));
    if (no) { say(no); say("\n"); }
    return !no;
}

/* --- the loader */

static void say_disk(u32 id) { for (u32 i = 0; i < SHOWN; i++) if (disks[i].size && disks[i].info.disk.id == id) { say_name(disks[i].info.disk.name, 24); return; } }
static void say_loader(const struct Grub* g) { if (g->disk == layout.disk.id) say("GRUB on this disk"); else { say("GRUB on "); say_disk(g->disk); } }
static void choose_loader(void) {
    char line[8]; u32 count = grub_list(&in, &layout, grubs, GRUBS), choice;
    plan.loader = LOADER_SDOS;
    if (!count) return;             /* nothing to choose */
    say("\nWhat starts SDOS?\n\n  0)  SDOS BootLDR, in the first sector of the disk\n");
    if (!layout.fresh) say("      With BIOS, other systems on this disk do not start then.\n");
    for (u32 i = 0; i < count; i++) {
        say("  "); say_number(i + 1U); say(")  "); say_loader(&grubs[i]); say("\n");
        if (grubs[i].no) { say("      You have to add SDOS in Linux: "); say(grubs[i].no); say("\n"); }
    }
    do { say("\nNumber of the boot loader (only Enter: 0): "); ask(line, sizeof(line)); choice = *line ? number(line) : 0; } while (choice > count);
    if (choice) { plan.grub = grubs[choice - 1U]; plan.loader = plan.grub.disk == layout.disk.id ? LOADER_GRUB_HERE : LOADER_GRUB_THERE; }
}
static void say_erased(void) {
    struct LayoutRow r; u32 n = 0;
    if (layout.fresh) { say("\nEverything on it WILL BE ERASED, other systems too.\n"); return; }
    say("\nTHESE WILL BE ERASED:\n");
    for (u32 i = 0; layout_row(&layout, i, &r); i++) if (r.number && *use_of(r.number)) { say("  partition "); say_number(r.number); say(", "); say_size(r.sectors); say(", now "); say(r.text); say("\n"); }
    n = (u32)layout.removed; if (n) { say("  "); say_number(n); say(n == 1U ? " deleted partition\n" : " deleted partitions\n"); }
    say("All other partitions stay as they are.\n");
}

static void not_installed(const char* then) { say("\n\nNOT INSTALLED: "); say(in.trouble); say("\n"); say(then); say("\n"); }
void app_main(const struct KernelApi* table) {
    char line[16];
    api = table;
    api->clear();
    say("SDOS INSTALLER\n==============\n\nThis puts SDOS on a disk of this computer. It asks before it erases anything.\n\n");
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
        plan = (struct InstallPlan){.layout = &layout, .data.journal = 1};
        say("\nOnly Enter  the whole disk, with a GPT\nM           the whole disk, with an MBR for old computers\nP           choose the partitions\nWhere on this disk: ");
        ask(line, sizeof(line));
        if (!(same(line, "p") || same(line, "P") ? choose_parts(&info, disks[choice - 1U].flags) : choose_whole(&info, disks[choice - 1U].flags, same(line, "m") || same(line, "M")))) continue;
        ask_data(&plan.data);
        choose_loader();
        struct LayoutRow system, data; (void)layout_find(&layout, layout.system, &system); (void)layout_find(&layout, layout.data, &data);
        say("\nDisk "); say_number(choice); say(" ("); say_name(info.name, sizeof(info.name)); say(", "); say_size(info.sectors);
        say(") will have\n  SYSTEM  "); say_size(system.sectors); say(", FAT32\n  DATA    "); say_size(data.sectors);
        say(plan.data.fat32 ? ", FAT32" : plan.data.journal ? ", SDFS" : ", SDFS without a journal");
        if (plan.data.compress) say(", compressed");
        if (plan.data.encrypt) say(", encrypted");
        say("\n  Start   "); if (plan.loader == LOADER_SDOS) say("SDOS BootLDR"); else say_loader(&plan.grub);
        say(layout.table.kind == TABLE_GPT ? ", GPT\n" : ", MBR\n"); say_erased();
        say("Type ERASE in capital letters to go on, anything else to go back: ");
        ask(line, sizeof(line));
        if (!same(line, "ERASE")) { say("Nothing was changed.\n"); continue; }
        say("\nInstalling...\n");
        int rc = install_run(&in, &plan);
        if (rc < 0) {
            not_installed(!in.touched ? "Nothing was changed on the disk." : layout.fresh ? "The disk is erased and cannot start. You can try again." :
                          "SYSTEM and DATA are erased, SDOS cannot start. You can try again.");
            continue;
        }
        say("\n\nSDOS is installed.\n");
        if (rc) { say("\nGRUB has no entry for SDOS yet: "); say(in.trouble); say("\nAdd it in Linux. The lines are on the SYSTEM partition, in " GRUB_MANUAL "\n"); }
        else if (plan.loader != LOADER_SDOS) say("\nChoose SDOS in the menu of GRUB. If there is no menu, hold Shift or press Esc\nwhile the computer starts.\n");
        say("\nTake the installer medium out and press Enter to restart: ");
        ask(line, sizeof(line));
        api->power_reboot();
        break;
    }
    install_close(&in);
}
