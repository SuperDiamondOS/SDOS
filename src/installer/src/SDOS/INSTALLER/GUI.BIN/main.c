/* The graphical installer. The work itself is in src/installer/src/engine, the same as for the text
   installer; here are only the pages. */
#include "../../../engine/engine.h"
#include "screen.h"

#define SHOWN 16U
#define ON_PAGE 5U

enum Press { LEAVE = 1, BACK_TO, NEXT, AGAIN, MORE, LESS_SYSTEM, MORE_SYSTEM, SYSTEM_FIELD, AS_SDFS, AS_FAT32, JOURNAL, COMPRESS, ENCRYPT, PASSWORD, PASSWORD_AGAIN, SURE, INSTALL, RESTART, DISK = 100 };
struct Found { struct StorageDiskInfo disk; u32 generation; const char* no; struct Line now; };

static struct Installer in;
static struct Found found[SHOWN];
static u32 disks, first_shown;
static int chosen = -1, sure;
static struct InstallPlan plan;
static char system_mib[10], password_again[INSTALL_PASSWORD_MOST + 1U];
static const char *now_doing = "Starting", *problem;
static u32 now_percent, now_step, drawn_at;

/* --- what is in this computer */

static void look_at_disks(void) {
    disks = 0; chosen = -1; first_shown = 0;
    for (; disks < SHOWN; disks++) {
        struct StorageRequest r = {.size = sizeof(r), .index = disks}; struct Found* f = &found[disks]; u32 parts = 0;
        if (ui.api->storage_control(STORAGE_DISKS, &r, sizeof(r))) break;
        *f = (struct Found){.disk = r.info.disk, .generation = r.flags};
        f->no = install_refused(&in, &f->disk);
        for (u32 i = 0; i < 256U; i++) {
            struct StorageRequest p = {.size = sizeof(p), .index = i};
            if (ui.api->storage_control(STORAGE_PARTITIONS, &p, sizeof(p))) break;
            if (p.info.partition.disk_id == f->disk.id) parts++;
        }
        if (!parts) add(&f->now, "No partitions");
        else add(add_number(&f->now, parts), parts == 1U ? " partition" : " partitions");
        for (u32 i = 0; i < 64U && f->now.n < 56U; i++) {
            struct StorageRequest v = {.size = sizeof(v), .index = i};
            if (ui.api->storage_control(STORAGE_VOLUMES, &v, sizeof(v))) break;
            if (v.info.volume.disk_id == f->disk.id) add_name(add(&f->now, ", "), v.info.volume.label[0] ? v.info.volume.label : v.info.volume.filesystem, 16);
        }
    }
}
static u32 number(const char* s) {
    u32 n = 0;
    for (; *s; s++) { if (*s < '0' || *s > '9' || n > 99999999U) return 0; n = n * 10U + (u32)(*s - '0'); }
    return n;
}
static void set_system(u32 mib) {
    u32 most = install_system_most(&in, &found[chosen].disk); struct Line l = {{0}, 0};
    if (mib < in.system_least) mib = in.system_least;
    if (mib > most) mib = most;
    add_number(&l, mib); for (u32 i = 0; i <= l.n && i < sizeof(system_mib); i++) system_mib[i] = l.text[i];
}
static int system_fits(void) { u32 n = number(system_mib); return n >= in.system_least && n <= install_system_most(&in, &found[chosen].disk); }

/* --- the pages */

static void warn(int y, const char* a, const char* b) { box(36, y, 568, 34, 52); frame(36, y, 568, 34, DANGER); text(48, y + 8, WARNING, a); text(48, y + 20, TEXT, b); }

static void draw_disks(void) {
    screen_begin("Install SDOS", "1 of 4");
    text(36, 76, TEXT, "On which disk?");
    for (u32 i = first_shown; i < disks && i < first_shown + ON_PAGE; i++) {
        const struct Found* f = &found[i]; int y = 96 + (int)(i - first_shown) * 58; struct Line name = {{0}, 0}, more = {{0}, 0};
        if (!f->no) item(ITEM_ROW, DISK + (int)i, 36, y, 568, 50);
        box(36, y, 568, 50, (int)i == chosen ? MAIN : PART);
        box(50, y + 11, 34, 28, f->no ? LINE : SYSTEM_PART); box(54, y + 31, 6, 3, f->no ? PART : 46);
        add_size(add(add_name(&name, f->disk.name, 48), ", "), f->disk.sectors);
        text(100, y + 14, f->no ? QUIET - 4 : TEXT, name.text);
        if (f->no) add(add(&more, "Not possible: "), f->no); else add(&more, f->now.text);
        text(100, y + 29, QUIET - (f->no ? 4 : 0), more.text);
    }
    if (!disks) text(36, 110, WARNING, "There is no disk in this computer that SDOS has a driver for.");
    button(LEAVE, 36, 418, 130, PLAIN, "Leave"); button(AGAIN, 176, 418, 130, PLAIN, "Look again");
    if (disks > ON_PAGE) button(MORE, 316, 418, 130, PLAIN, "More disks");
    if (chosen >= 0) button(NEXT, 474, 418, 130, MAIN, "Next"); else no_button(474, 418, 130, "Next");
}
static void draw_bar(int y) {
    const struct StorageDiskInfo* d = &found[chosen].disk; u32 all = (u32)(d->sectors >> 11), system = number(system_mib); struct Line a = {{0}, 0}, b = {{0}, 0};
    while (all >> 20) { all >>= 1; system >>= 1; }
    int w = (int)(system * 560U / (all ? all : 1U)); if (w < 74) w = 74;
    if (w > 486) w = 486;
    box(36, y, 568, 54, LINE); box(40, y + 4, w, 46, SYSTEM_PART); box(42 + w, y + 4, 558 - w, 46, DATA_PART);
    text(46, y + 14, TEXT, "SYSTEM"); text(48 + w, y + 14, TEXT, "DATA");
    add_size(&a, (unsigned long long)number(system_mib) * MIB); text(46, y + 30, TEXT, a.text);
    add_size(&b, d->sectors - (unsigned long long)(number(system_mib) + 2U) * MIB); text(48 + w, y + 30, TEXT, b.text);
}
static void draw_sizes(void) {
    struct Line l = {{0}, 0}, name = {{0}, 0};
    screen_begin("The new partitions", "2 of 4");
    add_size(add(add_name(&name, found[chosen].disk.name, 48), ", "), found[chosen].disk.sectors);
    text(36, 78, TEXT, name.text); text(36, 92, QUIET, found[chosen].now.text);
    if (system_fits()) draw_bar(114);
    text(36, 192, TEXT, "Size of SYSTEM in MiB");
    button(LESS_SYSTEM, 36, 210, 40, PLAIN, "-"); field(SYSTEM_FIELD, 84, 212, 110, system_mib, sizeof(system_mib), 0); button(MORE_SYSTEM, 202, 210, 40, PLAIN, "+");
    add_number(add(add_number(&l, in.system_least), " to "), install_system_most(&in, &found[chosen].disk));
    text(256, 219, system_fits() ? QUIET : WARNING, l.text);
    text(36, 256, QUIET, "SYSTEM has SDOS itself. DATA has your files, accounts and programs."); text(36, 270, QUIET, "512 MiB for SYSTEM leave room for updates.");
    warn(330, "EVERYTHING ON THIS DISK WILL BE ERASED", "Other systems and files too. Nothing happens before page 4.");
    button(BACK_TO, 36, 418, 130, PLAIN, "Back");
    if (system_fits()) button(NEXT, 474, 418, 130, MAIN, "Next"); else no_button(474, 418, 130, "Next");
}
static const char* data_trouble(void) {
    if (plan.data.fat32 || !plan.data.encrypt) return 0;
    const char* no = install_no_encryption(); if (!no) no = install_bad_password(plan.data.password);
    for (u32 i = 0; !no; i++) { if (plan.data.password[i] != password_again[i]) no = "The two passwords are not the same."; if (!plan.data.password[i]) break; }
    return no;
}
static void draw_data(void) {
    struct InstallData* d = &plan.data; const char* no = data_trouble();
    screen_begin("The DATA partition", "3 of 4");
    mark(AS_SDFS, ITEM_CHOICE, 36, 76, 568, !d->fat32, "SDFS (recommended)", "The file system of SDOS: properties of files, large files, journal");
    mark(AS_FAT32, ITEM_CHOICE, 36, 108, 568, d->fat32, "FAT32 (not recommended)", "Other systems can read it. No journal, no file over 4 GiB");
    if (d->fat32) warn(150, "FAT32 HAS NO JOURNAL", "A power cut while something is written can damage files and folders.");
    else {
        mark(JOURNAL, ITEM_TICK, 60, 150, 544, d->journal, "Journaled", "Keeps the partition in order when the power fails");
        mark(COMPRESS, ITEM_TICK, 60, 182, 544, d->compress, "Compressed", "Simple files take less space; reading and writing takes longer");
        mark(ENCRYPT, ITEM_TICK, 60, 214, 544, d->encrypt, "Encrypted", "SDOS asks for a password at every start. Takes long to install");
        if (d->encrypt) {
            text(84, 256, TEXT, "Password"); field(PASSWORD, 180, 250, 300, d->password, sizeof(d->password), 1);
            text(84, 284, TEXT, "Once more"); field(PASSWORD_AGAIN, 180, 278, 300, password_again, sizeof(password_again), 1);
            text(84, 310, no ? WARNING : QUIET, no ? no : "Without this password nobody can read DATA again, not even you.");
        }
        if (!d->journal) warn(340, "WITHOUT A JOURNAL A POWER CUT CAN DESTROY DATA", "Only turn it off on a disk where nothing important will be.");
    }
    button(BACK_TO, 36, 418, 130, PLAIN, "Back");
    if (!no) button(NEXT, 474, 418, 130, MAIN, "Next"); else no_button(474, 418, 130, "Next");
}
static void draw_sure(void) {
    const struct InstallData* d = &plan.data; struct Line disk = {{0}, 0}, system = {{0}, 0}, data = {{0}, 0};
    screen_begin("Ready to install", "4 of 4");
    add_size(add(add_name(&disk, found[chosen].disk.name, 48), ", "), found[chosen].disk.sectors);
    add(add_size(&system, plan.system_sectors), ", FAT32"); add(add_size(&data, plan.data_sectors), d->fat32 ? ", FAT32" : ", SDFS");
    if (!d->fat32) { add(&data, d->journal ? ", journaled" : ", no journal"); if (d->compress) add(&data, ", compressed"); if (d->encrypt) add(&data, ", encrypted"); }
    text(36, 84, QUIET, "Disk"); text(130, 84, TEXT, disk.text); text(36, 104, QUIET, "SYSTEM"); text(130, 104, TEXT, system.text);
    text(36, 124, QUIET, "DATA"); text(130, 124, TEXT, data.text); text(36, 144, QUIET, "Starts with"); text(130, 144, TEXT, "the SDOS boot loader, on computers with BIOS and with UEFI");
    draw_bar(172);
    box(36, 250, 568, 90, 52); frame(36, 250, 568, 90, DANGER);
    large(52, 264, WARNING, "ALL OF THIS WILL BE ERASED"); text(52, 290, TEXT, found[chosen].now.text);
    mark(SURE, ITEM_TICK, 50, 312, 540, sure, "Yes, erase this disk", 0);
    button(BACK_TO, 36, 418, 130, PLAIN, "Back");
    if (sure) button(INSTALL, 474, 418, 130, DANGER, "Erase, install"); else no_button(474, 418, 130, "Erase, install");
}
static void draw_progress(const char* title) {
    struct Line l = {{0}, 0};
    /* Writing and comparing both partitions; SDFS is also prepared, and perhaps encrypted. */
    u32 most = (4U + !plan.data.fat32 + (!plan.data.fat32 && plan.data.encrypt)) * 100U, whole = now_step > 1U ? (now_step - 2U) * 100U + now_percent : 0;
    screen_begin(title, "");
    if (now_step) {
        text(36, 120, TEXT, "Installing..."); box(36, 138, 568, 24, LINE); box(38, 140, (int)((whole > most ? most : whole) * 564U / most), 20, MAIN);
        text(36, 330, WARNING, "Do not switch off the computer and do not take the medium out.");
    }
    add(add_number(add(add(&l, now_doing), "  "), now_percent), "%");
    text(36, 200, TEXT, l.text); box(36, 216, 568, 12, LINE); box(37, 217, (int)(now_percent * 566U / 100U), 10, DATA_PART);
}
static void draw_done(void) {
    screen_begin("SDOS is installed", "");
    box(290, 100, 60, 60, DATA_PART); for (int i = 0; i < 12; i++) { box(302 + i, 130 + i, 5, 5, TEXT); } for (int i = 0; i < 24; i++) box(313 + i, 141 - i, 5, 5, TEXT);
    text(36, 200, TEXT, "Take the installer medium out, then restart the computer."); text(36, 218, QUIET, "At its first start SDOS asks for the accounts of this computer.");
    button(RESTART, 474, 418, 130, MAIN, "Restart");
}
static void draw_problem(void) {
    screen_begin("Not installed", "");
    text(36, 90, WARNING, problem); text(36, 110, TEXT, in.touched ? "The disk is erased and cannot start. You can try again." : "Nothing was changed on the disk.");
    button(LEAVE, 36, 418, 130, PLAIN, "Leave"); button(AGAIN, 474, 418, 130, MAIN, "Try again");
}
static void draw_bad_medium(void) {
    screen_begin("This medium cannot be used", ""); text(36, 90, WARNING, in.trouble); text(36, 110, TEXT, "Nothing was changed. Write the installer to the medium again.");
    button(LEAVE, 474, 418, 130, MAIN, "Leave");
}

/* --- what happens */

static void progress(void* context, const char* what, u32 percent) {
    u32 now = ui.api->uptime_ms();
    if (what != now_doing && now_step) now_step++;
    int fresh = what != now_doing; now_doing = what; now_percent = percent;
    while (ui.api->read_char_nonblock()) { }        /* keys that were pressed meanwhile are for no page */
    if (!fresh && percent < 100U && now - drawn_at < 100U) return;
    drawn_at = now; screen_check(); draw_progress(context); screen_end();
}
/* 1: installed. 0: start over. -1: leave. */
static int install(void) {
    now_step = 1; now_doing = ""; now_percent = 0;
    int rc = install_run(&in, &plan); now_step = 0;
    for (u32 i = 0; i < sizeof(password_again); i++) plan.data.password[i] = password_again[i] = 0;
    ui.dirty = 1; ui.focus = 0; ui.buttons = 0xff;
    if (!rc) { while (screen_ask(draw_done) != RESTART) ui.dirty = 1; return 1; }
    problem = in.trouble;
    return screen_ask(draw_problem) == AGAIN ? 0 : -1;
}
static int go(void (**page)(void), void (*to)(void), int focus) { *page = to; ui.focus = focus; ui.dirty = 1; return 0; }
static int run(void) {
    void (*page)(void) = draw_disks;
    look_at_disks(); ui.focus = AGAIN; if (disks) for (u32 i = 0; i < disks; i++) if (!found[i].no) { ui.focus = DISK + (int)i; break; }
    ui.dirty = 1;
    for (;;) {
        int id = screen_ask(page); struct InstallData* d = &plan.data;
        if (ui.api->desktop_start(DESKTOP_EXIT_PENDING) > 0) return -1;
        ui.dirty = 1;
        if (page == draw_disks) {
            if (id == LEAVE || id == -1) return -1;
            if (id == AGAIN) return 0;
            if (id == MORE) { first_shown = first_shown + ON_PAGE < disks ? first_shown + ON_PAGE : 0; }
            if (id >= DISK) { chosen = id - DISK; set_system(in.system_usual); ui.focus = NEXT; }
            if (id == NEXT) { plan = (struct InstallPlan){.data = {.journal = 1}}; go(&page, draw_sizes, NEXT); }
        } else if (page == draw_sizes) {
            if (id == BACK_TO || id == -1) go(&page, draw_disks, DISK + chosen);
            if (id == LESS_SYSTEM || id == MORE_SYSTEM) { u32 n = number(system_mib); set_system(id == MORE_SYSTEM ? n + 64U : n > 64U ? n - 64U : 0); }
            if (id == NEXT) go(&page, draw_data, NEXT);
        } else if (page == draw_data) {
            if (id == BACK_TO || id == -1) go(&page, draw_sizes, NEXT);
            if (id == AS_SDFS || id == AS_FAT32) d->fat32 = id == AS_FAT32;
            if (id == JOURNAL) d->journal ^= 1;
            if (id == COMPRESS) d->compress ^= 1;
            if (id == ENCRYPT) { d->encrypt ^= 1; if (d->encrypt) ui.focus = PASSWORD; }
            if (id == NEXT) {
                struct InstallData keep = *d;
                install_whole_disk(&found[chosen].disk, found[chosen].generation, number(system_mib), &plan);
                plan.data = keep; sure = 0; go(&page, draw_sure, BACK_TO);
            }
        } else {
            if (id == BACK_TO || id == -1) go(&page, draw_data, NEXT);
            if (id == SURE) sure ^= 1;
            if (id == INSTALL) return install();
        }
    }
}
void app_main(const struct KernelApi* api) {
    int rc = 0;
    if (screen_open(api)) { api->print("The graphical installer needs a screen with graphics. Use the text installer.\n"); return; }
    if (install_open(&in, api, progress, "Install SDOS")) { ui.dirty = 1; (void)screen_ask(draw_bad_medium); }
    else { in.context = "Installing SDOS"; while (!(rc = run())) { } }
    install_close(&in); screen_close();
    if (rc > 0) api->power_reboot();
}
