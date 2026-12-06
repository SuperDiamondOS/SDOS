#ifndef EZBOOT_DATA_SECURITY_H
#define EZBOOT_DATA_SECURITY_H
#include "storage_api.h"
#include "storage_crypto.h"

/* Separate from account/OOBE forms: never retain or reuse this credential. */
struct DataUnlockForm {
    char password[128], confirm[128];
    usize overflow[2];
    int focus, after_cr;
    const char* message;
};
static const char* const data_warning[] = {
    "A full reset re-encrypts data with a NEW key; it may take time.",
    "No anti-rollback protection or physical flash secure erase.",
    "Keep power and media connected until the reset completes."
};
static const char* const data_weak_warning =
    "Power-loss safety is unverified. Keep the drive and power connected.";

#define DATA_STEP_BUDGET 4U
#define DATA_PROGRESS_TEXT_SIZE 72
struct DataProgress {
    u32 flags, state;
    /* The crypto ABI reports 4096-byte logical blocks, not bytes. */
    unsigned long long completed, total;
};

static int data_active(const struct DataProgress* p) {
    return p->state == STORAGE_CRYPTO_CONVERT || p->state == STORAGE_CRYPTO_FINALIZE;
}

static int data_query(const struct KernelApi* a, u32 op, struct DataProgress* p) {
    struct StorageEncryptionRequest r = {
        .size = sizeof(r), .version = STORAGE_CRYPTO_VERSION, .mount_path = "/data"
    };
    int rc = a->storage_control(op, &r, sizeof(r));
    *p = (struct DataProgress){r.flags, r.state, r.completed, r.total};
    if (!rc) rc = r.result;
    if (!rc && (r.version != STORAGE_CRYPTO_VERSION || r.state > STORAGE_CRYPTO_ERROR ||
                r.completed > r.total)) rc = STORAGE_INVALID;
    ez_wipe(&r, sizeof(r));
    return rc;
}

static void data_clear_fields(struct DataUnlockForm* f) {
    ez_wipe(f->password, sizeof(f->password));
    ez_wipe(f->confirm, sizeof(f->confirm));
    ez_wipe(f->overflow, sizeof(f->overflow));
    f->focus = 0;
}

static const char* data_validate(const struct DataUnlockForm* f) {
    if (f->overflow[0] || f->overflow[1]) return "Password too long. Use at most 127 characters.";
    if (ui_length(f->password) < 8) return "Use at least 8 characters for the data-unlock password.";
    if (ez_equal(f->password, "KRNL_DEFAULTPASS")) return "The built-in default password is not allowed. Choose a new one.";
    if (!ez_equal(f->password, f->confirm)) return "Data-unlock passwords do not match. Re-enter both fields.";
    return 0;
}

static u8 data_key(struct DataUnlockForm* f, u8 ch) {
    if (!ch) return 0;
    if (f->after_cr && ch == '\n') { f->after_cr = 0; return 0; }
    f->after_cr = ch == '\r';
    return ch;
}

static struct UiRect data_field(const struct UiLayout* l, int field) {
    return (struct UiRect){l->left, 246 + field * 62, l->width, 34};
}

static void data_draw(struct GuiCanvas* c, const struct UiLayout* l,
                      const struct DataUnlockForm* f, u32 flags) {
    ui_background(c);
    ui_large_text(c, l->left, 84, "Set data-unlock password");
    gui_draw_text(c, l->left, 118, UI_TEXT, "Replace the factory data key and password before continuing.");
    gui_draw_text(c, l->left, 136, UI_TEXT, "On every boot, this is needed BEFORE account login.");
    gui_draw_text(c, l->left, 154, UI_MUTED, "Choose a different password from your account/root passwords.");
    for (int i = 0; i < 3; i++)
        gui_draw_text(c, l->left, 174 + i * 16, UI_ERROR, data_warning[i]);
    gui_draw_text(c, l->left, 232, UI_TEXT, "New data-unlock password (8-127 characters)");
    ui_field(c, data_field(l, 0), f->password, 1, f->focus == 0);
    gui_draw_text(c, l->left, 294, UI_TEXT, "Confirm data-unlock password");
    ui_field(c, data_field(l, 1), f->confirm, 1, f->focus == 1);
    ui_message(c, l->left, 354, l->width, f->message);
    if (flags & STORAGE_CRYPTO_WEAK_DURABILITY)
        gui_draw_text(c, l->left, 394, UI_ERROR, data_weak_warning);
    ui_button(c, l->next, "Reset data key", f->focus == 2);
    ui_button(c, l->cli, "Use CLI", f->focus == 3);
    gui_present(c);
}

/* The i686 app runtime intentionally has no hosted 64-bit division helpers. */
static unsigned long long data_divide(unsigned long long value, unsigned divisor,
                                      unsigned* remainder) {
    unsigned long long quotient = 0;
    unsigned rem = 0;
    for (unsigned bit = 64; bit--;) {
        rem = (rem << 1) | (unsigned)((value >> bit) & 1U);
        if (rem >= divisor) { rem -= divisor; quotient |= 1ULL << bit; }
    }
    *remainder = rem;
    return quotient;
}

static void data_number(char* out, unsigned long long value) {
    char reverse[20];
    int n = 0, i = 0;
    do {
        unsigned remainder;
        value = data_divide(value, 10, &remainder);
        reverse[n++] = (char)('0' + remainder);
    } while (value);
    while (n) out[i++] = reverse[--n];
    out[i] = 0;
}

static unsigned data_percent(const struct DataProgress* p) {
    if (!p->total) return p->state == STORAGE_CRYPTO_DONE ? 100 : 0;
    /* Compare against rounded-up thresholds without overflowing total * 100. */
    unsigned percent = 0;
    unsigned remainder;
    unsigned long long hundreds = data_divide(p->total, 100, &remainder);
    while (percent < 100) {
        unsigned next = percent + 1;
        unsigned long long threshold = hundreds * next + (remainder * next + 99) / 100;
        if (p->completed < threshold) break;
        percent = next;
    }
    return percent;
}

static void data_progress_text(const struct DataProgress* p, char* percent, char* counts) {
    data_number(percent, data_percent(p));
    usize n = ui_length(percent);
    percent[n++] = '%'; percent[n] = 0;
    data_number(counts, p->completed);
    n = ui_length(counts);
    ez_copy(counts + n, " / ", 4); n += 3;
    data_number(counts + n, p->total); n = ui_length(counts);
    ez_copy(counts + n, " blocks (4096 bytes each)", 26);
}

static struct UiRect data_bar(const struct UiLayout* l) {
    return (struct UiRect){l->left, 258, l->width, 24};
}

static void data_status_draw(struct GuiCanvas* c, const struct UiLayout* l,
                             const struct DataProgress* p) {
    char percent[5], counts[DATA_PROGRESS_TEXT_SIZE];
    data_progress_text(p, percent, counts);
    ui_background(c);
    int done = p->state == STORAGE_CRYPTO_DONE;
    ui_large_text(c, l->left, 120, done ? "Data-key reset complete" : p->state == STORAGE_CRYPTO_FINALIZE ?
                  "Finalizing data key" : "Resetting data key");
    gui_draw_text(c, l->left, 174, UI_TEXT, done ? "Data is now encrypted with the new key." :
                  "Re-encrypting data with a new key. This may take time.");
    gui_draw_text(c, l->left, 198, UI_TEXT, done ? "Data volume is writable. Continuing to account setup." :
                  "Data volume is read-only. Account setup stays locked.");
    if (!done) gui_draw_text(c, l->left, 220, UI_MUTED, "Keep power and media connected. Do not reboot or cancel.");
    struct UiRect bar = data_bar(l);
    gui_fill_rect(c, bar.x, bar.y, bar.w, bar.h, UI_PANEL);
    int filled = bar.w * (int)data_percent(p) / 100;
    if (filled) gui_fill_rect(c, bar.x, bar.y, filled, bar.h, UI_ACCENT);
    gui_draw_text(c, l->left, 302, UI_TEXT, percent);
    gui_draw_text(c, l->left, 326, UI_MUTED, counts);
    if (p->flags & STORAGE_CRYPTO_WEAK_DURABILITY)
        gui_draw_text(c, l->left, 358, UI_ERROR, data_weak_warning);
    gui_present(c);
}

static void data_stop(const struct KernelApi* a, struct DataUnlockForm* f,
                      struct GuiCanvas* c, const struct UiLayout* l, const char* reason) {
    ez_wipe(f, sizeof(*f));
    if (c) {
        ui_background(c);
        ui_large_text(c, l->left, 120, "Data reset stopped");
        ui_message(c, l->left, 174, l->width, reason);
        gui_draw_text(c, l->left, 230, UI_TEXT, "Reboot; use your NEW data-unlock password if reset began.");
        gui_draw_text(c, l->left, 262, UI_MUTED, "Recovery may resume on boot. Do not retry this reset now.");
        gui_draw_text(c, l->left, 294, UI_ERROR, "Account creation and login remain locked.");
        gui_present(c);
    }
    a->print("EZBOOT: "); a->print(reason); a->print("\n");
    hold_supervisor(a, "Reboot; use your NEW data-unlock password if reset began.\n"
                       "Recovery may resume on boot. Do not retry this reset now.\n"
                       "Account creation is blocked; login remains locked.\n");
}

static const char* const data_unavailable =
    "Full DAK reset requires the new v2 format and working physical flush. "
    "Password-only rewrap is not a secure data-key reset.";

static void data_progress(const struct KernelApi* a, struct DataUnlockForm* f,
                          struct GuiCanvas* c, const struct UiLayout* l) {
    struct DataProgress p;
    unsigned previous_percent = 0, previous_state = 0;
    int first = 1;
    for (;;) {
        /* A closed desktop may no longer own a drawable surface. Hold without
           touching its framebuffer, rather than tearing down into login. */
        if (c && (a->desktop_start(DESKTOP_STATUS) <= 0 || a->desktop_start(DESKTOP_EXIT_PENDING)))
            data_stop(a, f, 0, 0, "Reset UI interrupted. Conversion is not cancelled; reboot to recover.");
        int rc = data_query(a, STORAGE_CRYPTO_GET_PROGRESS, &p);
        if (rc || p.state == STORAGE_CRYPTO_ERROR)
            data_stop(a, f, c, l, "Data-key reset failed or is UNCERTAIN. Do not retry on this boot.");
        if (p.state == STORAGE_CRYPTO_DONE && (p.flags & STORAGE_CRYPTO_ENCRYPTED) &&
            !(p.flags & (STORAGE_CRYPTO_DEFAULT_KEY | STORAGE_CRYPTO_READ_ONLY)) &&
            p.completed == p.total) {
            if (c) { data_status_draw(c, l, &p); a->yield(); }
            else {
                char percent[5], counts[DATA_PROGRESS_TEXT_SIZE];
                data_progress_text(&p, percent, counts);
                a->print("Data-key reset complete: "); a->print(percent);
                a->print(" - "); a->print(counts); a->print(". Data volume is writable.\n");
            }
            return;
        }
        if (!data_active(&p) || !(p.flags & STORAGE_CRYPTO_ENCRYPTED) ||
            !(p.flags & STORAGE_CRYPTO_READ_ONLY))
            data_stop(a, f, c, l, "Cannot verify an active, read-only reset or safe completion.");
        unsigned percent_done = data_percent(&p);
        if (first || percent_done != previous_percent || p.state != previous_state) {
            if (c) data_status_draw(c, l, &p);
            else {
                char percent[5], counts[DATA_PROGRESS_TEXT_SIZE];
                if (first && (p.flags & STORAGE_CRYPTO_WEAK_DURABILITY)) {
                    a->print(data_weak_warning); a->print("\n");
                }
                data_progress_text(&p, percent, counts);
                a->print(p.state == STORAGE_CRYPTO_FINALIZE ? "Finalizing data key: " : "Resetting data key: ");
                a->print(percent); a->print(" - "); a->print(counts); a->print("\n");
            }
        }
        first = 0; previous_percent = percent_done; previous_state = p.state;
        a->yield();
        if (c && (a->desktop_start(DESKTOP_STATUS) <= 0 || a->desktop_start(DESKTOP_EXIT_PENDING)))
            data_stop(a, f, 0, 0, "Reset UI interrupted. Conversion is not cancelled; reboot to recover.");
        if ((u8)a->read_char_nonblock() == 27)
            data_stop(a, f, c, l, "Reset UI interrupted. Conversion is not cancelled; reboot to recover.");
        struct StorageEncryptionRequest r = {
            .size = sizeof(r), .version = STORAGE_CRYPTO_VERSION,
            .budget = DATA_STEP_BUDGET, .mount_path = "/data"
        };
        rc = a->storage_control(STORAGE_CRYPTO_STEP, &r, sizeof(r));
        if (!rc) rc = r.result;
        if (!rc && r.state == STORAGE_CRYPTO_ERROR) rc = STORAGE_IO;
        ez_wipe(&r, sizeof(r));
        if (rc) data_stop(a, f, c, l, "Data-key reset failed or is UNCERTAIN. Do not retry on this boot.");
        /* Bound kernel work and yield before the next snapshot/STEP pair. */
        a->yield();
    }
}

static int data_prepare(const struct KernelApi* a, struct DataUnlockForm* f,
                        struct GuiCanvas* c, const struct UiLayout* l, const struct DataProgress* p) {
    if (p->state == STORAGE_CRYPTO_ERROR)
        data_stop(a, f, c, l, "Data-key reset failed or is UNCERTAIN. Do not retry on this boot.");
    if (data_active(p)) { data_progress(a, f, c, l); return 1; }
    if (!(p->flags & STORAGE_CRYPTO_CAN_RESET))
        data_stop(a, f, c, l, data_unavailable);
    if (p->flags & STORAGE_CRYPTO_READ_ONLY)
        data_stop(a, f, c, l, "Data volume is read-only; a new data-key reset cannot begin.");
    return 0;
}

static int data_submit(const struct KernelApi* a, struct DataUnlockForm* f,
                       struct GuiCanvas* canvas, const struct UiLayout* layout) {
    f->message = data_validate(f);
    if (f->message) { data_clear_fields(f); return STORAGE_INVALID; }
    struct StorageEncryptionRequest request = {
        .size = sizeof(request), .version = STORAGE_CRYPTO_VERSION, .mount_path = "/data"
    };
    request.password_length = (u32)ui_length(f->password);
    ez_copy((char*)request.password, f->password, sizeof(request.password));
    data_clear_fields(f);
    if (canvas) {
        ui_background(canvas);
        ui_large_text(canvas, layout->left, 120, "Starting data-key reset");
        gui_draw_text(canvas, layout->left, 174, UI_TEXT, "Keep power and media connected. Please wait...");
        gui_present(canvas);
    } else a->print("Starting full data-key reset. This may take time.\n"
                   "Data volume will be read-only; account setup stays locked.\n"
                   "Keep power and media connected. Please wait...\n");
    /* Present progress before the synchronous password KDF/storage operation. */
    a->yield();
    int rc = a->storage_control(STORAGE_RESET_DAK, &request, sizeof(request));
    if (!rc) rc = request.result;
    if (!rc && request.state == STORAGE_CRYPTO_ERROR) rc = STORAGE_IO;
    ez_wipe(&request, sizeof(request));
    if (rc) data_stop(a, f, canvas, layout, rc == STORAGE_UNSUPPORTED ? data_unavailable :
                     "Data-key reset failed or is UNCERTAIN. Do not retry on this boot.");
    data_progress(a, f, canvas, layout);
    return 0;
}

static void data_cli(const struct KernelApi* a, struct DataUnlockForm* f, const struct DataProgress* p) {
    if (data_active(p)) a->print("Resuming data-key reset. Data volume is read-only; account setup stays locked.\n");
    if (data_prepare(a, f, 0, 0, p)) return;
    for (;;) {
        a->clear();
        a->print("SDOS EZBOOT - Set data-unlock password\n"
                 "Replace the factory data key and password before continuing.\n"
                 "On every boot, it is needed BEFORE account login.\n"
                 "Choose a different password from your account/root passwords.\n");
        for (int i = 0; i < 3; i++) { a->print(data_warning[i]); a->print("\n"); }
        if (p->flags & STORAGE_CRYPTO_WEAK_DURABILITY) {
            a->print(data_weak_warning); a->print("\n");
        }
        if (f->message) { a->print(f->message); a->print("\n"); }
        for (int field = 0; field < 2; field++) {
            char* text = field ? f->confirm : f->password;
            ez_wipe(text, 128); f->overflow[field] = 0;
            a->print(field ? "Confirm data-unlock password: " : "New data-unlock password (8-127 characters): ");
            for (;;) {
                u8 ch = data_key(f, (u8)a->read_char());
                if (ch == '\r' || ch == '\n') { a->print("\n"); break; }
                int changed = edit_field(text, 128, &f->overflow[field], ch);
                if (changed < 0) a->print("\b \b");
                if (changed > 0) a->put_char('*');
                if (!ch) a->yield();
            }
        }
        int rc = data_submit(a, f, 0, 0);
        if (!rc) return;
    }
}

/* 1 = reset complete, 0 = continue in CLI, -1 = unsafe GUI teardown. */
static int data_gui(const struct KernelApi* a, struct DataUnlockForm* f, const struct DataProgress* p) {
    if (!a->window_surface || !a->window_region || !a->window_present) return 0;
    if (connect_gui(a)) return close_gui(a) ? -1 : 0;
    if (a->desktop_start(DESKTOP_SHELL)) return close_gui(a) ? -1 : 0;
    struct GuiCanvas canvas;
    gui_canvas_init(&canvas, a, FORM_WIDTH, FORM_HEIGHT);
    if (!canvas.managed || !canvas.fb || !canvas.current_fb ||
        canvas.view_w < FORM_WIDTH || canvas.view_h < FORM_HEIGHT) {
        gui_canvas_close(&canvas);
        return close_gui(a) ? -1 : 0;
    }
    struct UiLayout layout = ui_layout(canvas.view_w, canvas.view_h);
    int dirty = 1, result = data_prepare(a, f, &canvas, &layout, p);
    u8 previous = 0;
    struct GuiMouseInput mouse;
    if (!gui_mouse_sample(&canvas, a, 0, &mouse)) previous = mouse.buttons;
    while (!result && a->desktop_start(DESKTOP_STATUS) > 0 && !a->desktop_start(DESKTOP_EXIT_PENDING)) {
        if (dirty) { data_draw(&canvas, &layout, f, p->flags); dirty = 0; }
        u8 key = data_key(f, (u8)a->read_char_nonblock());
        int submit = 0, cli = key == 27;
        if (key == '\t') f->focus = (f->focus + 1) % 4;
        else if (key == '\r' || key == '\n') {
            if (!f->focus) f->focus = 1;
            else if (f->focus == 3) cli = 1;
            else submit = 1;
        } else if (key && f->focus < 2) {
            edit_field(f->focus ? f->confirm : f->password, 128, &f->overflow[f->focus], key);
            f->message = f->overflow[f->focus] ? "Password too long. Use Backspace." : 0;
        }
        if (key) dirty = 1;
        if (!gui_mouse_sample(&canvas, a, previous, &mouse)) {
            if (mouse.left_pressed) {
                if (ui_hit(mouse.view_x, mouse.view_y, layout.cli)) cli = 1;
                if (ui_hit(mouse.view_x, mouse.view_y, layout.next)) submit = 1;
                for (int i = 0; i < 2; i++)
                    if (ui_hit(mouse.view_x, mouse.view_y, data_field(&layout, i))) f->focus = i;
                dirty = 1;
            }
            previous = mouse.buttons;
        }
        if (cli) break;
        if (submit) {
            int rc = data_submit(a, f, &canvas, &layout);
            if (!rc) { result = 1; break; }
            dirty = 1;
        }
        a->yield();
    }
    data_clear_fields(f);
    gui_clear(&canvas, UI_BG); gui_present(&canvas); gui_canvas_close(&canvas);
    return close_gui(a) ? -1 : result;
}

static void data_security(const struct KernelApi* a) {
    if (!a->storage_control) return;
    struct DataUnlockForm form = {0};
    struct DataProgress p;
    int rc = data_query(a, STORAGE_CRYPTO_INFO, &p);
    if (rc == STORAGE_UNSUPPORTED) {
        /* Compatibility detection only. Never fall back to password-only REKEY. */
        struct StorageDataSecurity legacy = {.size = sizeof(legacy)};
        rc = a->storage_control(STORAGE_DATA_SECURITY, &legacy, sizeof(legacy));
        p = (struct DataProgress){.flags = legacy.flags};
        ez_wipe(&legacy, sizeof(legacy));
        if (rc == STORAGE_UNSUPPORTED) return;
    }
    if (rc) data_stop(a, &form, 0, 0,
                     "Cannot verify data security; reset may have failed or be UNCERTAIN.");
    if (p.state == STORAGE_CRYPTO_DONE &&
        (p.completed != p.total || !(p.flags & STORAGE_CRYPTO_ENCRYPTED) ||
         (p.flags & (STORAGE_CRYPTO_DEFAULT_KEY | STORAGE_CRYPTO_READ_ONLY))))
        data_stop(a, &form, 0, 0, "Cannot verify safe, writable completion of the data-key reset.");
    if (!data_active(&p) && p.state != STORAGE_CRYPTO_ERROR &&
        (!(p.flags & STORAGE_CRYPTO_ENCRYPTED) ||
         !(p.flags & (STORAGE_CRYPTO_DEFAULT_KEY | STORAGE_CRYPTO_READ_ONLY)))) return;
    int setup = !complete(a) && !configured(a);
    int result = display_gui(a, setup) ? data_gui(a, &form, &p) : 0;
    if (result < 0) {
        ez_wipe(&form, sizeof(form));
        hold_supervisor(a, "EZBOOT: security screen did not stop; login remains locked.\n");
    }
    if (!result) data_cli(a, &form, &p);
    ez_wipe(&form, sizeof(form));
}
#endif
