/* The file cache of programs with threads; posix.c includes this file.
   Without it every small write inside a file goes to the drive at once and every question about
   a name walks through its folders, one after the other for all threads: on a USB stick a
   thread that saves then stops all others. Here reads and writes work on blocks in memory, and
   what was changed is written about two seconds later by the saver thread, when files are
   renamed or fsync()ed, before other programs start and at the end. What is known about a name
   is believed for two seconds. New, renamed and deleted files are on the drive at once.
   Not used between fork() and the end of the child: its memory is put back. */
#define CB 65536UL                      /* a block; its pages have one bit each in valid and dirty */
#define CP 4096UL
#define C_RUN (256UL << 10)             /* most that is written at once */
#define C_HELD 16                       /* so many files can be replaced at the same time */
#define C_LATER 2000UL                  /* ms until changes are written, and that names are believed */
struct CBlock { unsigned short valid, dirty; int loading; unsigned used; char data[]; };
/* disk: how long the file is on the drive; low: first changed byte that is there already */
struct CFile { struct CFile* next; int users, writing, dead, dirty, mine; off_t disk, size, low; unsigned long since; long mtime; size_t room; struct CBlock** b; char path[512]; };
struct CInfo { unsigned long at; long mtime; off_t size; int type, plain; char path[232]; };     /* type 0: there is no such file; plain: not a link */
struct Cache { volatile int lock; int blocks, limit, dirty, files; unsigned clock, changes, holds; struct CFile* file[128]; struct CInfo info[512]; struct { int on; char path[512]; } held[C_HELD]; };
static struct Cache* K;
static int c_on(void) { return K && !S->fork; }
static void c_lock(void) { while (__sync_lock_test_and_set(&K->lock, 1)) api->yield(); }
static void c_unlock(void) { __sync_lock_release(&K->lock); }
static void c_wait(void) { c_unlock(); (void)api->thread_wait(0, 0, 1); c_lock(); }
static unsigned c_hash(const char* p) { unsigned h = 2166136261U; for (; *p; p++) h = (h ^ (unsigned)(*p >= 'a' && *p <= 'z' ? *p - 32 : *p)) * 16777619U; return h ^ h >> 15; }
static long c_time(void) { struct timespec t; return clock_now(CLOCK_REALTIME, &t) ? 0 : t.tv_sec; }
/* path itself or something in that folder */
static int c_in(const char* p, const char* path) { size_t n = strlen(path); return !strncasecmp(p, path, n) && (!p[n] || p[n] == '/'); }
static struct CFile* c_find(const char* path) { struct CFile* f = K->file[c_hash(path) & 127]; while (f && strcasecmp(f->path, path)) f = f->next; return f; }
static void c_forget(const char* path);
static struct CBlock* c_block(struct CFile* f, size_t i) { return i < f->room ? f->b[i] : 0; }

/* Says on the console why something could not be read or written: the program itself may hear of it
   much later, while it works on another file. Without c_lock(). */
static char* c_text(char* q, const char* s) { while (*s) *q++ = *s++; *q = 0; return q; }
static char* c_number(char* q, const char* name, long v) {
    char d[24]; int n = 0; unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v; q = c_text(q, name); if (v < 0) *q++ = '-';
    do d[n++] = (char)('0' + u % 10); while (u /= 10); while (n) *q++ = d[--n]; *q = 0; return q;
}
static void c_report(const char* what, const char* path, off_t at, size_t n, off_t disk, off_t size, int rc) {
    char line[800], *q = line; usize real = 0; int there = !api->fs_get_file_size(path, &real); if (!api->print) return;
    q = c_text(c_text(c_text(c_text(q, "\nFILE CACHE: "), what), " failed: "), path);
    q = c_number(c_number(c_number(q, " code ", rc), " bytes ", (long)n), " at ", (long)at);
    q = c_number(c_number(c_number(q, " size here ", (long)size), " written ", (long)disk), " on the drive ", there ? (long)real : -1L); c_text(q, "\n");
    api->print(line);
}

/* ---- files that are being replaced -------------------------------------------------------------
   Emptying, renaming and deleting are several steps on the drive, seconds on a slow stick. Who
   opened such a file in between would go on with a size that is no longer true, and its next
   write would fail. So one thread holds the names, and the others wait. */
static int c_held(const char* path) { for (int i = 0; i < C_HELD; i++) if (K->held[i].on && c_in(path, K->held[i].path)) return 1; return 0; }
/* b may be 0. Both at once: two threads cannot wait for each other. */
static void c_hold(const char* a, const char* b) {
    if (!c_on()) return; c_lock();
    for (;;) {
        int free[2], n = 0, busy = 0;
        for (int i = 0; i < C_HELD; i++) {
            const char* h = K->held[i].path; if (!K->held[i].on) { if (n < 2) free[n++] = i; continue; }
            if (c_in(a, h) || c_in(h, a) || (b && (c_in(b, h) || c_in(h, b)))) busy = 1;
        }
        if (!busy && n == 2) { K->holds++; K->held[free[0]].on = 1; strcpy(K->held[free[0]].path, a); if (b) { K->held[free[1]].on = 1; strcpy(K->held[free[1]].path, b); } break; }
        c_wait();
    }
    c_unlock();
}
/* What was known about the names is forgotten in the same moment. */
static void c_release(const char* a, const char* b) {
    if (!c_on()) return; c_lock(); c_forget(a); if (b) c_forget(b);
    for (int i = 0; i < C_HELD; i++) if (K->held[i].on && (!strcmp(K->held[i].path, a) || (b && !strcmp(K->held[i].path, b)))) K->held[i].on = 0;
    c_unlock();
}

/* ---- names ----------------------------------------------------------------------------------- */
static struct CInfo* c_info(const char* path) { return &K->info[c_hash(path) & 511]; }
static void c_know(const char* path, int type, off_t size, long mtime) {       /* with c_lock() */
    struct CInfo* e = c_info(path); if (strlen(path) >= sizeof(e->path)) return;
    int plain = !strcmp(e->path, path) && e->plain; strcpy(e->path, path); e->type = type; e->size = size; e->mtime = mtime; e->plain = plain; e->at = now_ms();
}
static void c_forget(const char* path) { K->changes++; for (int i = 0; i < 512; i++) if (K->info[i].path[0] && c_in(K->info[i].path, path)) K->info[i].path[0] = 0; }
static void c_changed(const char* path) { if (c_on()) { c_lock(); c_forget(path); c_unlock(); } }
static void c_ask(const char* path, struct CInfo* i) {
    struct FsMetadataRequest m; memset(&m, 0, sizeof(m)); m.size = sizeof(m); strcpy(m.path, path); i->type = 0; i->size = 0; i->mtime = 0;
    if (!api->storage_control(STORAGE_FS_METADATA_GET, &m, sizeof(m))) { i->type = m.info.is_directory ? F_DIR : F_FILE; i->size = m.info.is_directory ? 0 : m.info.byte_size; if (m.info.valid & FS_META_MODIFIED) i->mtime = stamp(&m.info.modified); }
    else if (api->fs_is_dir(path)) i->type = F_DIR;
    else if (api->fs_is_file(path)) { usize n = 0; (void)api->fs_get_file_size(path, &n); i->type = F_FILE; i->size = (off_t)n; }
}
/* What is there: F_FILE, F_DIR or 0. mine: by the thread that holds the name. */
static int c_stat_by(const char* path, struct CInfo* out, int mine) {
    c_lock(); while (!mine && c_held(path)) c_wait(); struct CFile* f = c_find(path); struct CInfo* e = c_info(path);
    if (f && (f->dirty || f->writing)) { out->type = F_FILE; out->size = f->size; out->mtime = f->mtime; c_unlock(); return F_FILE; }
    if (e->path[0] && !strcmp(e->path, path) && e->type >= 0 && now_ms() - e->at < C_LATER) { *out = *e; c_unlock(); return out->type; }
    unsigned was = K->changes, holds = K->holds; c_unlock(); c_ask(path, out); c_lock();
    if (!mine && holds != K->holds) { c_unlock(); return c_stat_by(path, out, 0); }        /* it may have been away just then */
    if (was == K->changes) c_know(path, out->type, out->size, out->mtime); c_unlock(); return out->type;
}
static int c_stat(const char* path, struct CInfo* out) { return c_stat_by(path, out, 0); }
/* 1: known not to be a link. A path is looked at again and again by File.getCanonicalPath(). */
static int c_plain(const char* path) { c_lock(); struct CInfo* e = c_info(path); int yes = e->plain && !strcmp(e->path, path) && now_ms() - e->at < C_LATER; c_unlock(); return yes; }
static void c_no_link(const char* path) {
    struct CInfo i; if (strlen(path) >= sizeof(i.path)) return; (void)c_stat(path, &i);
    c_lock(); struct CInfo* e = c_info(path); if (!strcmp(e->path, path)) e->plain = 1; c_unlock();
}

/* ---- blocks (all with c_lock(); those that use the drive let go of it meanwhile) --------------- */
static void c_free(struct CFile* f, size_t i) { struct CBlock* b = f->b[i]; if (!b) return; if (b->dirty) { f->dirty--; K->dirty--; } K->blocks--; f->b[i] = 0; api->mem_free(b); }
static void c_destroy(struct CFile* f) { for (size_t i = 0; i < f->room; i++) c_free(f, i); api->mem_free(f->b); api->mem_free(f); }
static void c_reap(void) {              /* files of which nothing is in memory */
    for (int h = 0; h < 128; h++) for (struct CFile** q = &K->file[h]; *q;) {
        struct CFile* f = *q; int any = f->users || f->writing || f->dirty; for (size_t i = 0; i < f->room && !any; i++) any = f->b[i] != 0;
        if (any) { q = &f->next; continue; } *q = f->next; K->files--; c_destroy(f);
    }
}
static int c_evict(void) {
    struct CFile* from = 0; size_t at = 0; unsigned oldest = 0;
    for (int h = 0; h < 128; h++) for (struct CFile* f = K->file[h]; f; f = f->next) if (!f->writing) for (size_t i = 0; i < f->room; i++) {
        struct CBlock* b = f->b[i]; if (!b || b->dirty || b->loading) continue; unsigned age = K->clock - b->used; if (!from || age > oldest) { from = f; at = i; oldest = age; } }
    if (!from) return 0; c_free(from, at); return 1;
}
static struct CBlock* c_new(struct CFile* f, size_t i) {
    if (i >= f->room) { size_t room = f->room ? f->room : 4; while (room <= i) room *= 2; struct CBlock** b = api->mem_realloc(f->b, room * sizeof(*b)); if (!b) return 0; memset(b + f->room, 0, (room - f->room) * sizeof(*b)); f->b = b; f->room = room; }
    while (K->blocks >= K->limit && c_evict());         /* all changed: a few more than the limit */
    struct CBlock* b = api->mem_alloc(sizeof(*b) + CB); while (!b && c_evict()) b = api->mem_alloc(sizeof(*b) + CB); if (!b) return 0;
    b->valid = b->dirty = 0; b->loading = 0; b->used = ++K->clock; K->blocks++; return f->b[i] = b;
}
/* Fills what is missing of a block. 0: done, or another thread was at it: look again. */
static int c_load(struct CFile* f, size_t i) {
    struct CBlock* b = c_block(f, i); if (b && b->loading) { c_wait(); return 0; }
    if (!b && !(b = c_new(f, i))) return -ENOMEM; if (b->valid == 0xffff) return 0;
    char* to = b->data; off_t at = (off_t)(i * CB); off_t disk = f->disk, size = f->size; usize got = 0, n = at >= disk ? 0 : disk - at < (off_t)CB ? (usize)(disk - at) : CB; int bad = 0, rc;
    b->loading = 1; c_unlock();
    if (b->valid && !(to = api->mem_alloc(CB))) bad = -ENOMEM;
    for (usize done = 0; !bad && done < n; done += got) if ((rc = api->fs_read_area(f->path, (usize)at + done, to + done, n - done, &got)) || !got) { bad = -EIO; c_report("reading", f->path, at + (off_t)done, n - done, disk, size, rc); }
    if (!bad) memset(to + n, 0, CB - n);
    c_lock(); if (!bad && to != b->data) for (size_t p = 0; p < 16; p++) if (!(b->valid >> p & 1)) memcpy(b->data + p * CP, to + p * CP, CP);
    if (to && to != b->data) { c_unlock(); api->mem_free(to); c_lock(); }
    b->loading = 0; if (!bad) b->valid = 0xffff; else if (!b->valid) c_free(f, i); return bad;
}
static unsigned c_pages(size_t in, size_t n) { size_t a = in / CP, z = (in + n - 1) / CP; return ((2U << z) - 1) & ~((1U << a) - 1); }
/* s 0: zeros */
static int c_put(struct CFile* f, off_t at, const char* s, size_t n) {
    while (n) {
        size_t i = (size_t)at / CB, in = (size_t)at % CB, part = n < CB - in ? n : CB - in; struct CBlock* b = c_block(f, i);
        if (b && b->loading) { c_wait(); continue; }
        if (!b && !(b = c_new(f, i))) return -ENOMEM;
        unsigned pages = c_pages(in, part), load = 0;
        for (size_t p = in / CP; p <= (in + part - 1) / CP; p++) if (!(b->valid >> p & 1)) {
            off_t start = (off_t)(i * CB + p * CP), end = start + (off_t)CP; if (at <= start && at + (off_t)part >= end) continue;
            if (start < f->size) load = 1; else memset(b->data + p * CP, 0, CP);          /* new pages */
        }
        if (load) { int rc = c_load(f, i); if (rc) return rc; continue; }
        if (s) memcpy(b->data + in, s, part); else memset(b->data + in, 0, part);
        if (!b->dirty) { f->dirty++; K->dirty++; } b->dirty |= (unsigned short)pages; b->valid |= (unsigned short)pages; b->used = ++K->clock;
        if (at < f->low) f->low = at; if (!f->since) f->since = now_ms() | 1; at += (off_t)part; if (at > f->size) f->size = at; if (s) s += part; n -= part;
    }
    return 0;
}
/* One piece to the drive. A drive may refuse a write once and take it a moment later, and what is lost
   here is part of somebody's file: so a few times. Writing the same again does no harm; adding to the end
   is only repeated if the size says that nothing was added. Without c_lock(). */
static int c_out(const char* path, off_t at, const char* s, size_t n, int append, off_t disk, off_t size) {
    int rc = 0;
    for (int tries = 0; tries < 6; tries++) {
        if (tries) { unsigned long t = now_ms() + (50UL << tries); while (now_ms() < t) api->yield(); }
        if (append && tries) { usize real = 0; if (api->fs_get_file_size(path, &real)) return rc; if ((off_t)real == at + (off_t)n) return 0; if ((off_t)real != at) return rc; }
        rc = append ? api->fs_append_file(path, s, (usize)n) : api->fs_write_area(path, (usize)at, s, (usize)n); if (!rc) return 0;
        c_report(append ? "appending" : "writing", path, at, n, disk, size, rc);
    }
    return rc;
}
/* Writes the changes of a file; what changes meanwhile may stay for the next time. */
static void c_flush(struct CFile* f) {
    f->users++; while (f->writing) c_wait();
    if (f->dirty && !f->dead) {
        f->writing = 1; f->since = 0; off_t low = f->low; f->low = 1L << 62; char* run = 0; int bad = 0; size_t page = 0; c_unlock(); run = api->mem_alloc(C_RUN); c_lock(); while (!run && c_evict()) run = api->mem_alloc(C_RUN); if (!run) bad = -ENOMEM;
        while (!bad && !f->dead && f->dirty) {
            struct CBlock* b = 0; for (; page < f->room * 16; page++) { b = f->b[page / 16]; if (!b) { page |= 15; continue; } if (b->dirty >> page % 16 & 1) break; }
            if (page >= f->room * 16) break;
            if ((off_t)(page * CP) > f->disk) page = (size_t)f->disk / CP;                    /* the end grew behind us */
            off_t at = (off_t)(page * CP), end = at; size_t n = 0; if (f->low < low) low = f->low;
            for (; n < C_RUN; n += CP, page++) { b = c_block(f, page / 16); unsigned bit = 1U << page % 16; if (!b || !(b->dirty & bit)) break; memcpy(run + n, b->data + page % 16 * CP, CP); b->dirty &= (unsigned short)~bit; if (!b->dirty) { f->dirty--; K->dirty--; } }
            if (!n) { bad = -EIO; off_t disk = f->disk, size = f->size; c_unlock(); c_report("finding what to write", f->path, at, 0, disk, size, 0); c_lock(); break; }
            end = at + (off_t)n; if (end > f->size) end = f->size; int rc = 0; off_t disk = f->disk, size = f->size, from = at < disk && disk < end && disk - at < (off_t)CP && low >= disk ? disk : at; c_unlock();
            if (from < disk) { off_t to = end < disk ? end : disk; if (to > from && (rc = c_out(f->path, from, run + (from - at), (size_t)(to - from), 0, disk, size))) bad = -EIO; from = to; }
            if (!bad && end > disk && (rc = c_out(f->path, from, run + (from - at), (size_t)(end - from), 1, disk, size))) bad = -ENOSPC;
            c_lock(); if (!bad && end > f->disk) f->disk = end;
        }
        if (run) { c_unlock(); api->mem_free(run); c_lock(); }
        f->writing = 0;
        if (bad) {                       /* lost, as with a full drive; the program hears of it at its next write or close */
            if (!f->dead) S->hot.late = bad; f->size = f->disk; for (size_t i = 0; i < f->room; i++) { while (f->b[i] && f->b[i]->loading) c_wait(); c_free(f, i); }
        }
        if (f->dirty && !f->since) f->since = now_ms() | 1; if (!f->dirty) f->since = 0;
        K->changes++; if (!f->dead) c_know(f->path, F_FILE, f->disk, f->mtime);
    }
    f->users--;
}
/* A file by its name, with users counted; 0: no such file. */
static struct CFile* c_open(const char* path) {
    for (;;) {
        c_lock(); while (c_held(path)) c_wait(); struct CFile* f = c_find(path); if (f) { f->users++; return f; } unsigned was = K->changes; c_unlock();
        struct CInfo i; if (c_stat(path, &i) != F_FILE) return 0; struct CFile* n = api->mem_alloc(sizeof(*n)); if (!n) return 0;
        memset(n, 0, sizeof(*n)); n->disk = n->size = i.size; n->low = 1L << 62; n->mtime = i.mtime; n->users = 1; strcpy(n->path, path); c_lock();
        if (was != K->changes || c_held(path) || c_find(path)) { c_unlock(); api->mem_free(n); continue; }
        if (++K->files > 512) c_reap(); struct CFile** q = &K->file[c_hash(path) & 127]; n->next = *q; *q = n; return n;
    }
}
static void c_close(struct CFile* f) { f->users--; c_unlock(); }

/* ---- for posix.c ------------------------------------------------------------------------------- */
/* -1: not from here */
static long c_read(const char* path, char* s, size_t n, off_t* pos) {
    struct CFile* f = c_open(path); if (!f) return -1; long done = 0; int rc = 0;
    if (n >= 1UL << 20) { c_flush(f); c_close(f); return -1; }        /* large pieces directly */
    while (n && *pos < f->size) {
        size_t i = (size_t)*pos / CB, in = (size_t)*pos % CB, part = n < CB - in ? n : CB - in; if ((off_t)part > f->size - *pos) part = (size_t)(f->size - *pos);
        struct CBlock* b = c_block(f, i); unsigned pages = c_pages(in, part);
        if (!b || (b->valid & pages) != pages) { if ((rc = c_load(f, i))) break; continue; }
        memcpy(s, b->data + in, part); b->used = ++K->clock; s += part; n -= part; done += (long)part; *pos += (off_t)part;
    }
    c_close(f); return done || !rc ? done : rc;
}
static long c_write(const char* path, const char* s, size_t n, off_t* pos, int append) {
    struct CFile* f = c_open(path); if (!f) { c_report("opening", path, *pos, n, -1, -1, 0); return -EIO; } if (append) *pos = f->size; int rc = 0;
    if (*pos > f->size) rc = c_put(f, f->size, 0, (size_t)(*pos - f->size));
    if (!rc) rc = c_put(f, *pos, s, n); f->mtime = c_time(); f->mine = 1; if (!rc) *pos += (off_t)n;
    if (K->dirty > K->limit / 4) c_flush(f);
    c_close(f); return rc ? rc : (long)n;
}
static long c_size(const char* path) { struct CFile* f = c_open(path); if (!f) return -EIO; long n = f->size; c_close(f); return n; }
static void c_sync(const char* path) { if (!c_on()) return; c_lock(); struct CFile* f = c_find(path); if (f) c_flush(f); c_unlock(); }
/* Files that are due, or all. */
static void c_sync_all(int all) {
    if (!c_on()) return; c_lock();
    for (int h = 0; h < 128; h++) {
        struct CFile* f; int tries = 0;
        do { for (f = K->file[h]; f; f = f->next) if (f->dirty && (all || now_ms() - f->since >= C_LATER)) break; if (f) c_flush(f); } while (f && ++tries < 1000);
        if (all) for (f = K->file[h]; f; f = f->next) if (f->writing) { c_wait(); h--; break; }
    }
    c_unlock();
}
/* Takes a file, or all in a folder, out of memory. keep: writes the changes first. */
static void c_drop(const char* path, int keep) {
    if (!c_on()) return; c_lock();
    for (int h = 0; h < 128; h++) for (struct CFile** q = &K->file[h]; *q;) {
        struct CFile* f = *q; if (*path && !c_in(f->path, path)) { q = &f->next; continue; }
        if (keep && f->dirty) { c_flush(f); q = &K->file[h]; continue; }
        *q = f->next; K->files--; f->dead = 1; while (f->users || f->writing) c_wait(); c_destroy(f); q = &K->file[h];
    }
    if (*path) c_forget(path); else { K->changes++; memset(K->info, 0, sizeof(K->info)); } c_unlock();
}
/* open(): another program may have changed the file since. */
static void c_look(const char* path, const struct CInfo* i) {
    c_lock(); struct CFile* f = c_find(path); int other = f && !f->dirty && !f->writing && !f->users && (f->size != i->size || (!f->mine && f->mtime != i->mtime)); c_unlock(); if (other) c_drop(path, 1);
}
/* Everything that is not changed goes: its blocks lie all over the memory and may be what keeps a large piece from being free. */
static void c_shrink(void) { if (!c_on()) return; c_lock(); while (c_evict()) { } c_unlock(); }
static void c_start(void) {
    if (K || !api->fs_write_area || !api->fs_append_file) return; struct SystemUsage u; memset(&u, 0, sizeof(u)); if (api->system_usage(&u, sizeof(u))) return;
    usize n = u.heap_free / 8 / CB; if (n < 32) return; struct Cache* k = api->mem_alloc(sizeof(*k)); if (!k) return; memset(k, 0, sizeof(*k)); k->limit = n > 1024 ? 1024 : (int)n; K = k;
}