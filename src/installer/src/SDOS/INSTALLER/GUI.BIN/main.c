/* The graphical installer. The work itself is in src/installer/src/engine, the same as for the text
   installer; here are only the pages. */
#include "../../../engine/engine.h"
#include "screen.h"

#define SHOWN 16U
#define ON_PAGE 5U
#define ROWS 8U
#define GRUBS 7U

enum Press { LEAVE = 1, BACK_TO, NEXT, AGAIN, MORE, LESS_SYSTEM, MORE_SYSTEM, SYSTEM_FIELD, AS_SDFS, AS_FAT32, JOURNAL, COMPRESS, ENCRYPT, PASSWORD, PASSWORD_AGAIN, SURE, INSTALL, RESTART, WHOLE, PARTS, AS_GPT, AS_MBR,
             USE_SYSTEM, USE_DATA, EMPTY, DELETE, NEW_MIB, NEW_PARTITION, NEW_GPT, NEW_MBR, MORE_ROWS, PLACE, PLACE_FIRST, PLACE_SIZE, PLACE_NOW, DISK = 100, ROW = 200, LOADER = 400 };
struct Found { struct StorageDiskInfo disk; u32 generation; const char* no; struct Line now; };

static struct Installer in;
static struct Found found[SHOWN];
static u32 disks, first_shown;
static int chosen = -1, sure;
static struct InstallPlan plan;
static struct Layout layout;
static int whole, gpt;                      /* the whole disk, with a new GPT */
static const char *unreadable, *refused;    /* the old table; the last change that was not possible */
static u32 first_row; static int picked = -1;
static char new_mib[10], place_first[10], place_size[10]; static int placing;
static struct Grub grubs[GRUBS]; static u32 grub_count, loader;     /* loader: 0 SDOS, or a number in grubs + 1 */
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
static void set_text(char* to, u32 room, u32 value) { struct Line l = {{0}, 0}; add_number(&l, value); for (u32 i = 0; i <= l.n && i < room; i++) to[i] = l.text[i]; }
static u32 number(const char* s) {
    u32 n = 0;
    for (; *s; s++) { if (*s < '0' || *s > '9' || n > 99999999U) return 0; n = n * 10U + (u32)(*s - '0'); }
    return n;
}
static void set_system(u32 mib) {
    u32 most = install_system_most(&in, &found[chosen].disk);
    if (mib < in.system_least) mib = in.system_least;
    if (mib > most) mib = most;
    set_text(system_mib, sizeof(system_mib), mib);
}
static int system_fits(void) { u32 n = number(system_mib); return n >= in.system_least && n <= install_system_most(&in, &found[chosen].disk); }

/* --- the pages */

static void warn(int y, const char* a, const char* b) { box(36, y, 568, 34, 52); frame(36, y, 568, 34, DANGER); text(48, y + 8, WARNING, a); text(48, y + 20, TEXT, b); }

static void draw_disks(void) {
    screen_begin("Install SDOS", "1 of 5");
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
static void draw_whole(void) {
    struct Line l = {{0}, 0};
    if (system_fits()) draw_bar(112);
    text(36, 180, TEXT, "Size of SYSTEM in MiB");
    button(LESS_SYSTEM, 36, 196, 40, PLAIN, "-"); field(SYSTEM_FIELD, 84, 198, 110, system_mib, sizeof(system_mib), 0); button(MORE_SYSTEM, 202, 196, 40, PLAIN, "+");
    add_number(add(add_number(&l, in.system_least), " to "), install_system_most(&in, &found[chosen].disk));
    text(256, 205, system_fits() ? QUIET : WARNING, l.text);
    text(36, 232, QUIET, "SYSTEM has SDOS itself. DATA has your files, accounts and programs."); text(36, 246, QUIET, "512 MiB for SYSTEM leave room for updates.");
    mark(AS_GPT, ITEM_CHOICE, 36, 268, 568, gpt, "GPT partition table", "For computers with UEFI and with BIOS");
    mark(AS_MBR, ITEM_CHOICE, 36, 300, 568, !gpt, "MBR partition table", "For very old computers, and for disks over 2 TiB");
    warn(344, "EVERYTHING ON THIS DISK WILL BE ERASED", "Other systems and files too. Nothing happens before page 5.");
}
static const char* use_of(u32 n) {
    return n == layout.system ? "SYSTEM, WILL BE ERASED" : n == layout.data ? "DATA, WILL BE ERASED" : layout.format[n] ? "EMPTY, WILL BE ERASED" : layout.fresh ? "New" : "";
}
static void action(int id, int x, const char* label, const char* no) { if (no) no_button(x, 300, 108, label); else button(id, x, 300, 108, PLAIN, label); }
static void draw_parts(void) {
    struct LayoutRow r; const char* no = refused ? refused : layout.table.kind == TABLE_NONE && unreadable ? unreadable : layout_trouble(&in, &layout);
    for (u32 i = 0; i < ROWS && layout_row(&layout, first_row + i, &r); i++) {
        struct Line name = {{0}, 0}, size = {{0}, 0}; int y = 110 + (int)i * 22, id = ROW + (int)(first_row + i), now = picked == (int)(first_row + i);
        item(ITEM_ROW, id, 36, y, 568, 20); box(36, y, 568, 20, now ? MAIN : PART);
        box(40, y + 4, 12, 12, !r.number ? LINE : r.number == layout.system ? SYSTEM_PART : r.number == layout.data ? DATA_PART : layout.format[r.number] ? DANGER : QUIET - 4);
        if (r.number) add_number(&name, r.number);
        text(60, y + 6, TEXT, name.text); add_size(&size, r.sectors); text(92, y + 6, TEXT, size.text);
        text(180, y + 6, r.number ? TEXT : QUIET, r.text); if (r.number) text(420, y + 6, WARNING, use_of(r.number));
    }
    if (picked >= 0 && layout_row(&layout, (u32)picked, &r)) {
        if (r.number) {
            action(USE_SYSTEM, 36, "As SYSTEM", layout_no_system(&in, &r)); action(USE_DATA, 151, "As DATA", layout_no_data(&in, &r));
            action(EMPTY, 266, layout.format[r.number] ? "Keep it" : "Make it empty", layout_no_format(&r)); action(DELETE, 381, "Delete", 0); action(PLACE, 496, "Move, resize", layout_no_place(&layout, &r));
        } else {
            struct Line l = {{0}, 0}; u32 n = number(new_mib);
            text(36, 309, TEXT, "Size in MiB"); field(NEW_MIB, 136, 302, 110, new_mib, sizeof(new_mib), 0);
            add_number(add(&l, "up to "), r.sectors / MIB); text(258, 309, QUIET, l.text);
            if (n && n <= r.sectors / MIB) button(NEW_PARTITION, 444, 300, 160, PLAIN, "New partition"); else no_button(444, 300, 160, "New partition");
        }
    } else text(36, 309, QUIET, layout.table.kind == TABLE_NONE ? "" : "Choose a partition or free space.");
    button(NEW_GPT, 36, 332, 134, PLAIN, "New GPT"); button(NEW_MBR, 181, 332, 134, PLAIN, "New MBR"); text(326, 341, QUIET, "A new table erases all partitions");
    if (no) text(36, 364, WARNING, no);
    warn(378, "SYSTEM AND DATA WILL BE ERASED", "What you delete or make empty too. Nothing happens before page 5.");
}
/* Where the partition on this page goes. 0: possible, and another place than now. */
static int place_wrong(const struct LayoutRow* r, unsigned long long* first, unsigned long long* sectors) {
    unsigned long long from, to; u32 a = number(place_first), n = number(place_size);
    layout_room(&layout, r, &from, &to);
    *first = a == r->first / MIB ? r->first : (unsigned long long)a * MIB; *sectors = n == r->sectors / MIB ? r->sectors : (unsigned long long)n * MIB;
    return !place_first[0] || !n || *first < from || *first + *sectors > to || (*first == r->first && *sectors == r->sectors);
}
static void draw_place(void) {
    struct LayoutRow r; struct Line name = {{0}, 0}, room = {{0}, 0}; unsigned long long first, sectors, from, to;
    screen_begin("Move or resize", "2 of 5");
    if (picked < 0 || !layout_row(&layout, (u32)picked, &r)) return;
    int wrong = place_wrong(&r, &first, &sectors); layout_room(&layout, &r, &from, &to);
    add(add(add_size(add(add_number(add(&name, "Partition "), r.number), ", "), r.sectors), ", "), r.text); text(36, 76, TEXT, name.text);
    text(36, 105, TEXT, "Start in MiB"); field(PLACE_FIRST, 150, 98, 110, place_first, sizeof(place_first), 0);
    text(300, 105, TEXT, "Size in MiB"); field(PLACE_SIZE, 404, 98, 110, place_size, sizeof(place_size), 0);
    add_number(add(add_number(add(&room, "Another place or size, between MiB "), (u32)(from / MIB)), " and "), (u32)(to / MIB)); text(36, 134, wrong ? WARNING : QUIET, room.text);
    box(36, 160, 568, 200, 52); frame(36, 160, 568, 200, DANGER); frame(39, 163, 562, 194, DANGER);
    large(256, 178, WARNING, "WARNING!"); large(136, 206, TEXT, "A POWER CUT CAN DESTROY"); large(96, 230, TEXT, "EVERYTHING ON THIS PARTITION");
    text(56, 264, TEXT, "Make a backup of it first, and connect a laptop to its charger.");
    text(56, 280, TEXT, "It can take hours on a large disk, and it cannot be stopped.");
    text(56, 296, WARNING, "This happens now, not on page 5.");
    mark(SURE, ITEM_TICK, 54, 324, 530, sure, "Yes, I have a backup", 0);
    button(BACK_TO, 36, 418, 130, PLAIN, "Back");
    if (sure && !wrong) button(PLACE_NOW, 474, 418, 130, DANGER, "Change it"); else no_button(474, 418, 130, "Change it");
}
static int layout_ready(void) { return whole ? system_fits() : !layout_trouble(&in, &layout); }
static void draw_where(void) {
    struct Line name = {{0}, 0}; struct LayoutRow r;
    screen_begin("Where on this disk?", "2 of 5");
    add(add(add_size(add(add_name(&name, found[chosen].disk.name, 24), ", "), found[chosen].disk.sectors), ": "), found[chosen].now.text);
    text(36, 72, QUIET, name.text);
    mark(WHOLE, ITEM_CHOICE, 36, 86, 220, whole, "The whole disk", 0); mark(PARTS, ITEM_CHOICE, 276, 86, 250, !whole, "Choose the partitions", 0);
    if (whole) draw_whole(); else draw_parts();
    button(BACK_TO, 36, 418, 130, PLAIN, "Back");
    if (!whole && layout_row(&layout, ROWS, &r)) button(MORE_ROWS, 250, 418, 140, PLAIN, "More partitions");
    if (layout_ready()) button(NEXT, 474, 418, 130, MAIN, "Next"); else no_button(474, 418, 130, "Next");
}
static struct Line* add_disk(struct Line* l, u32 id) {
    for (u32 i = 0; i < disks; i++) if (found[i].disk.id == id) return add_size(add(add_name(l, found[i].disk.name, 24), ", "), found[i].disk.sectors);
    return l;
}
static void draw_loader(void) {
    screen_begin("What starts SDOS?", "4 of 5");
    mark(LOADER, ITEM_CHOICE, 36, 78, 568, !loader, "SDOS BootLDR", layout.fresh ? "In the first sector of this disk" : "In the first sector. With BIOS, other systems there do not start then");
    for (u32 i = 0; i < grub_count; i++) {
        const struct Grub* g = &grubs[i]; struct Line name = {{0}, 0}, more = {{0}, 0};
        if (g->disk == layout.disk.id) add(&name, "GRUB on this disk"); else add_disk(add(&name, "GRUB on "), g->disk);
        if (g->no) add(add(&more, "You have to add SDOS in Linux: "), g->no); else add(&more, "Its menu gets an entry for SDOS");
        mark(LOADER + 1 + (int)i, ITEM_CHOICE, 36, 110 + (int)i * 32, 568, loader == i + 1U, name.text, more.text);
    }
    if (!grub_count) text(36, 124, QUIET, "There is no GRUB on the disks of this computer.");
    text(36, 356, QUIET, "SDOS keeps its loader in SYSTEM, also as the file /SDOS/BOOTLDR.BIN.");
    text(36, 370, QUIET, "Computers with UEFI can also start SYSTEM from their own boot menu.");
    button(BACK_TO, 36, 418, 130, PLAIN, "Back"); button(NEXT, 474, 418, 130, MAIN, "Next");
}
static const char* data_trouble(void) {
    if (plan.data.fat32 || !plan.data.encrypt) return 0;
    const char* no = install_no_encryption(); if (!no) no = install_bad_password(plan.data.password);
    for (u32 i = 0; !no; i++) { if (plan.data.password[i] != password_again[i]) no = "The two passwords are not the same."; if (!plan.data.password[i]) break; }
    return no;
}
static void draw_data(void) {
    struct InstallData* d = &plan.data; const char* no = data_trouble();
    screen_begin("The DATA partition", "3 of 5");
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
    const struct InstallData* d = &plan.data; struct Line disk = {{0}, 0}, system = {{0}, 0}, data = {{0}, 0}, start = {{0}, 0}, gone = {{0}, 0}; struct LayoutRow s, r; u32 emptied = 0;
    screen_begin("Ready to install", "5 of 5");
    (void)layout_find(&layout, layout.system, &s); (void)layout_find(&layout, layout.data, &r);
    add(add_disk(&disk, layout.disk.id), layout.table.kind == TABLE_GPT ? ", GPT" : ", MBR");
    add(add_size(add(add_number(add(&system, "Partition "), s.number), ", "), s.sectors), ", FAT32");
    add(add_size(add(add_number(add(&data, "Partition "), r.number), ", "), r.sectors), d->fat32 ? ", FAT32" : ", SDFS");
    if (!d->fat32) { add(&data, d->journal ? ", journaled" : ", no journal"); if (d->compress) add(&data, ", compressed"); if (d->encrypt) add(&data, ", encrypted"); }
    if (!loader) add(&start, "SDOS BootLDR"); else if (grubs[loader - 1U].disk == layout.disk.id) add(&start, "GRUB on this disk"); else add_disk(add(&start, "GRUB on "), grubs[loader - 1U].disk);
    text(36, 84, QUIET, "Disk"); text(130, 84, TEXT, disk.text); text(36, 104, QUIET, "SYSTEM"); text(130, 104, TEXT, system.text);
    text(36, 124, QUIET, "DATA"); text(130, 124, TEXT, data.text); text(36, 144, QUIET, "Starts with"); text(130, 144, TEXT, start.text);
    box(36, 196, 568, 144, 52); frame(36, 196, 568, 144, DANGER);
    if (layout.fresh) {
        large(52, 210, WARNING, "ALL OF THIS WILL BE ERASED"); text(52, 240, TEXT, "The whole disk:"); text(52, 254, TEXT, found[chosen].now.text);
    } else {
        large(52, 210, WARNING, "THESE WILL BE ERASED");
        add(add_number(add(&gone, "SYSTEM: partition "), s.number), ", now "); add(&gone, s.text); text(52, 240, TEXT, gone.text);
        gone = (struct Line){{0}, 0}; add(add_number(add(&gone, "DATA: partition "), r.number), ", now "); add(&gone, r.text); text(52, 254, TEXT, gone.text);
        for (u32 i = 1; i <= TABLE_ENTRIES; i++) emptied += layout.format[i] && i != layout.system && i != layout.data;
        gone = (struct Line){{0}, 0}; if (layout.removed) add(add_number(add(&gone, "Deleted partitions: "), (u32)layout.removed), "  ");
        if (emptied) add_number(add(&gone, "Emptied partitions: "), emptied);
        text(52, 268, TEXT, gone.text); text(52, 286, QUIET, "All other partitions stay as they are.");
    }
    mark(SURE, ITEM_TICK, 50, 312, 540, sure, layout.fresh ? "Yes, erase this disk" : "Yes, erase these partitions", 0);
    button(BACK_TO, 36, 418, 130, PLAIN, "Back");
    if (sure) button(INSTALL, 474, 418, 130, DANGER, "Erase, install"); else no_button(474, 418, 130, "Erase, install");
}
static void draw_progress(const char* title) {
    struct Line l = {{0}, 0};
    /* Writing and comparing both partitions; SDFS is also prepared, and perhaps encrypted. */
    u32 emptied = 0; for (u32 i = 1; i <= TABLE_ENTRIES; i++) emptied |= layout.format[i] && i != layout.system && i != layout.data;
    u32 most = (4U + emptied + !plan.data.fat32 + (!plan.data.fat32 && plan.data.encrypt)) * 100U, whole = now_step > 1U ? (now_step - 2U) * 100U + now_percent : 0;
    screen_begin(title, "");
    if (now_step) {
        text(36, 120, TEXT, "Installing..."); box(36, 138, 568, 24, LINE); box(38, 140, (int)((whole > most ? most : whole) * 564U / most), 20, MAIN);
        text(36, 330, WARNING, "Do not switch off the computer and do not take the medium out.");
    }
    if (placing) { large(96, 110, WARNING, "DO NOT SWITCH OFF THE COMPUTER"); text(36, 330, WARNING, "Without power everything on this partition can be lost."); }
    add(add_number(add(add(&l, now_doing), "  "), now_percent), "%");
    text(36, 200, TEXT, l.text); box(36, 216, 568, 12, LINE); box(37, 217, (int)(now_percent * 566U / 100U), 10, DATA_PART);
}
static void draw_done(void) {
    screen_begin("SDOS is installed", "");
    box(290, 100, 60, 60, DATA_PART); for (int i = 0; i < 12; i++) { box(302 + i, 130 + i, 5, 5, TEXT); } for (int i = 0; i < 24; i++) box(313 + i, 141 - i, 5, 5, TEXT);
    text(36, 200, TEXT, "Take the installer medium out, then restart the computer."); text(36, 218, QUIET, "At its first start SDOS asks for the accounts of this computer.");
    if (loader && !in.trouble) { text(36, 246, TEXT, "Choose SDOS in the menu of GRUB."); text(36, 260, QUIET, "If there is no menu, hold Shift or press Esc while the computer starts."); }
    if (loader && in.trouble) {
        text(36, 246, WARNING, "GRUB has no entry for SDOS yet:"); text(36, 260, WARNING, in.trouble);
        text(36, 280, TEXT, "Add it in Linux. The lines are on the SYSTEM partition, in the file"); text(36, 294, TEXT, GRUB_MANUAL);
    }
    button(RESTART, 474, 418, 130, MAIN, "Restart");
}
static void draw_problem(void) {
    screen_begin("Not installed", "");
    text(36, 90, WARNING, problem); text(36, 110, TEXT, in.touched ? (layout.fresh ? "The disk is erased and cannot start. You can try again." : "SYSTEM and DATA are erased, SDOS cannot start. You can try again.") : "Nothing was changed on the disk.");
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
    if (rc >= 0) { while (screen_ask(draw_done) != RESTART) ui.dirty = 1; return 1; }
    problem = in.trouble;
    return screen_ask(draw_problem) == AGAIN ? 0 : -1;
}
static int go(void (**page)(void), void (*to)(void), int focus) { *page = to; ui.focus = focus; ui.dirty = 1; return 0; }
/* The table as it is on the disk. */
static void read_layout(void) {
    unreadable = layout_read(&in, &layout, &found[chosen].disk, found[chosen].generation); refused = 0; picked = -1; first_row = 0;
}
static void pick(int row) {
    struct LayoutRow r; picked = row; refused = 0;
    if (layout_row(&layout, (u32)row, &r) && !r.number) set_text(new_mib, sizeof(new_mib), r.sectors / MIB);
}
/* At once: the kernel moves the partition with what is in it. */
static void place_now(void) {
    struct LayoutRow r; unsigned long long first, sectors; void* title = in.context;
    if (!layout_row(&layout, (u32)picked, &r) || place_wrong(&r, &first, &sectors)) return;
    in.context = "Move or resize"; placing = 1; now_step = 0; now_doing = ""; now_percent = 0;
    const char* no = layout_place(&in, &layout, &r, first, sectors);
    in.context = title; placing = 0; refused = no ? no : "The partition was changed.";
    for (u32 i = 0; layout_row(&layout, i, &r); i++) if (r.number && r.first == first) picked = (int)i;
    ui.buttons = 0xff;
}
static void change_layout(int id) {
    struct LayoutRow r; u32 n = 0;
    refused = 0;
    if (id == NEW_GPT || id == NEW_MBR) { refused = layout_new(&in, &layout, id == NEW_GPT ? TABLE_GPT : TABLE_MBR); picked = -1; first_row = 0; if (!refused) { pick(0); ui.focus = ROW; } return; }
    if (picked < 0 || !layout_row(&layout, (u32)picked, &r)) return;
    if (id == NEW_PARTITION && !r.number) { refused = layout_add(&in, &layout, r.first, number(new_mib), &n); ui.focus = ROW + picked; return; }
    if (!r.number) return;
    n = r.number;
    if (id == USE_SYSTEM) { if (layout.data == n) layout.data = 0; layout.system = layout.system == n ? 0 : n; layout.format[n] = 0; }
    if (id == USE_DATA) { if (layout.system == n) layout.system = 0; layout.data = layout.data == n ? 0 : n; layout.format[n] = 0; }
    if (id == EMPTY) { layout.format[n] ^= 1; if (layout.system == n) layout.system = 0; if (layout.data == n) layout.data = 0; }
    if (id == DELETE) { layout_remove(&layout, n); picked = -1; ui.focus = ROW; }
}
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
            if (id == NEXT) {
                plan = (struct InstallPlan){.layout = &layout, .data = {.journal = 1}}; loader = 0;
                read_layout(); gpt = found[chosen].disk.sectors <= 0x100000000ULL;
                /* A disk that has something on it: not all of it has to go. */
                whole = layout.table.kind == TABLE_NONE && !unreadable; go(&page, draw_where, whole ? NEXT : PARTS);
            }
        } else if (page == draw_where) {
            if (id == BACK_TO || id == -1) go(&page, draw_disks, DISK + chosen);
            if (id == WHOLE) whole = 1;
            if (id == PARTS && whole) { whole = 0; read_layout(); }
            if (id == AS_GPT) gpt = found[chosen].disk.sectors <= 0x100000000ULL;
            if (id == AS_MBR) gpt = 0;
            if (id == LESS_SYSTEM || id == MORE_SYSTEM) { u32 n = number(system_mib); set_system(id == MORE_SYSTEM ? n + 64U : n > 64U ? n - 64U : 0); }
            if (id == MORE_ROWS) { struct LayoutRow r; first_row += ROWS; if (!layout_row(&layout, first_row, &r)) first_row = 0; }
            if (id >= ROW && id < LOADER) pick(id - ROW);
            if (id >= USE_SYSTEM && id <= NEW_MBR && id != NEW_MIB) change_layout(id);
            if (id == PLACE) {
                struct LayoutRow r; (void)layout_row(&layout, (u32)picked, &r); sure = 0;
                set_text(place_first, sizeof(place_first), r.first / MIB); set_text(place_size, sizeof(place_size), r.sectors / MIB); go(&page, draw_place, PLACE_SIZE);
            }
            if (id == NEXT && layout_ready()) {
                if (whole && (refused = layout_whole(&in, &layout, gpt ? TABLE_GPT : TABLE_MBR, number(system_mib))) != 0) whole = 0;
                else go(&page, draw_data, NEXT);
            }
        } else if (page == draw_place) {
            if (id == SURE) sure ^= 1;
            if (id == PLACE_NOW) place_now();
            if (id == BACK_TO || id == -1 || id == PLACE_NOW) go(&page, draw_where, PARTS);
        } else if (page == draw_data) {
            if (id == BACK_TO || id == -1) go(&page, draw_where, NEXT);
            if (id == AS_SDFS || id == AS_FAT32) d->fat32 = id == AS_FAT32;
            if (id == JOURNAL) d->journal ^= 1;
            if (id == COMPRESS) d->compress ^= 1;
            if (id == ENCRYPT) { d->encrypt ^= 1; if (d->encrypt) ui.focus = PASSWORD; }
            if (id == NEXT) { grub_count = grub_list(&in, &layout, grubs, GRUBS); if (loader > grub_count) loader = 0; go(&page, draw_loader, NEXT); }
        } else if (page == draw_loader) {
            if (id == BACK_TO || id == -1) go(&page, draw_data, NEXT);
            if (id >= LOADER && id <= LOADER + (int)grub_count) loader = (u32)(id - LOADER);
            if (id == NEXT) {
                plan.loader = LOADER_SDOS;
                if (loader) { plan.grub = grubs[loader - 1U]; plan.loader = plan.grub.disk == layout.disk.id ? LOADER_GRUB_HERE : LOADER_GRUB_THERE; }
                sure = 0; go(&page, draw_sure, BACK_TO);
            }
        } else {
            if (id == BACK_TO || id == -1) go(&page, draw_loader, NEXT);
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
