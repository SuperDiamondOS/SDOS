#ifndef EZBOOT_SCREENS_H
#define EZBOOT_SCREENS_H

/* Private UI implementation, included after the supervisor's input helpers. */
#define GUIDE_ACCOUNTS 16
#define UI_BG 17
#define UI_PANEL 23
#define UI_ACCENT 44
#define UI_TEXT 255
#define UI_MUTED 248
#define UI_ERROR 203

enum GuideStep { GUIDE_WELCOME, GUIDE_USERS, GUIDE_ROOT, GUIDE_REVIEW };
struct GuideRow {
    char username[32], password[128], confirm[128];
    usize overflow[3];
};
struct Guide {
    struct GuideRow rows[GUIDE_ACCOUNTS];
    char root[2][128];
    usize root_overflow[2];
    int count, step, page, focus;
    const char* message;
};
struct UiRect { int x, y, w, h; };
struct UiLayout {
    int w, h, left, width, rows, row_y, column;
    struct UiRect back, next, cli, add, prev_page, next_page;
    struct UiRect password, accounts;
    int login_rows;
};
enum UiAction { UI_NONE, UI_BACK, UI_NEXT, UI_CLI, UI_ADD };

static usize ui_length(const char* text) {
    usize n = 0;
    while (text[n]) n++;
    return n;
}

static struct UiLayout ui_layout(int w, int h) {
    struct UiLayout l = {.w = w, .h = h};
    l.width = w - 80;
    if (l.width > 960) l.width = 960;
    l.left = (w - l.width) / 2;
    l.row_y = 158;
    l.rows = (h - 304) / 52;
    if (l.rows < 1) l.rows = 1;
    if (l.rows > 8) l.rows = 8;
    l.column = (l.width - 50) / 3;
    l.back = (struct UiRect){l.left, h - 64, 96, 32};
    l.next = (struct UiRect){l.left + l.width - 144, h - 64, 144, 32};
    l.cli = (struct UiRect){w - 156, 24, 132, 28};
    l.add = (struct UiRect){l.left, h - 140, 136, 30};
    l.prev_page = (struct UiRect){l.left + l.width - 152, h - 140, 68, 30};
    l.next_page = (struct UiRect){l.left + l.width - 68, h - 140, 68, 30};
    l.password = (struct UiRect){w / 2 - 144, h / 2 + 12, 288, 34};
    l.login_rows = (h - 208) / 34;
    if (l.login_rows > 6) l.login_rows = 6;
    if (l.login_rows < 1) l.login_rows = 1;
    l.accounts = (struct UiRect){24, h - 72 - l.login_rows * 34, 144, l.login_rows * 34};
    return l;
}

static struct UiRect guide_field(const struct UiLayout* l, int row, int field) {
    return (struct UiRect){l->left + field * l->column, l->row_y + row * 52, l->column - 10, 32};
}

static int ui_hit(int x, int y, struct UiRect r) {
    return gui_in_rect(x, y, r.x, r.y, r.w, r.h);
}

static void ui_number(char* out, unsigned value) {
    char reverse[11];
    int n = 0;
    do { reverse[n++] = (char)('0' + value % 10); value /= 10; } while (value);
    int i = 0;
    while (n) out[i++] = reverse[--n];
    out[i] = 0;
}

static void ui_large_text(struct GuiCanvas* c, int x, int y, const char* text) {
    usize size = 0;
    const u8* legacy = c->api->font_get_data ? c->api->font_get_data(FONT_KIND_GUI, &size) : 0;
    for (; *text; text++, x += 16) {
        struct SdosFontMask scratch;
        const struct SdosFontMask* glyph = sdos_font_mask(c->font, (u8)*text, legacy, (unsigned)size, 8, &scratch);
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++)
                if (glyph->rows[row] & (1U << col))
                    gui_fill_rect(c, x + col * 2, y + row * 2, 2, 2, UI_TEXT);
    }
}

static void ui_background(struct GuiCanvas* c) {
    gui_clear(c, UI_BG);
    gui_fill_rect(c, 0, c->view_h - 16, c->view_w, 16, UI_PANEL);
    gui_fill_rect(c, 24, 25, 4, 24, UI_ACCENT);
    gui_draw_text(c, 40, 33, UI_TEXT, "SDOS / EZBOOT");
}

static void ui_button(struct GuiCanvas* c, struct UiRect r, const char* text, int active) {
    gui_fill_rect(c, r.x, r.y, r.w, r.h, active ? UI_ACCENT : UI_PANEL);
    gui_draw_text(c, r.x + 10, r.y + (r.h - 8) / 2, active ? 16 : UI_TEXT, text);
}

static struct UiRect guide_continue(const struct UiLayout* l) {
    return (struct UiRect){l->w / 2 - 112, l->h / 2 + 88, 224, 40};
}

static void guide_status_draw(struct GuiCanvas* c, const struct UiLayout* l, int completed) {
    const char* title = completed ? "Setup complete" : "Setting up SDOS";
    const char* detail = completed ? "Your accounts are ready." : "Saving accounts and securing passwords.";
    const char* hint = completed ? "Continue to the sign-in screen." : "Please wait. Keep this drive connected.";
    ui_background(c);
    ui_large_text(c, (l->w - (int)ui_length(title) * 16) / 2, l->h / 2 - 56, title);
    gui_fill_rect(c, l->w / 2 - 32, l->h / 2 - 16, 64, 4, UI_ACCENT);
    gui_draw_text(c, (l->w - (int)ui_length(detail) * 8) / 2, l->h / 2 + 20, UI_TEXT, detail);
    gui_draw_text(c, (l->w - (int)ui_length(hint) * 8) / 2, l->h / 2 + 44, UI_MUTED, hint);
    if (completed) {
        struct UiRect button = guide_continue(l);
        ui_button(c, button, "Continue", 1);
        gui_draw_text(c, l->w / 2 - 72, button.y + button.h + 24, UI_MUTED, "Enter to continue");
    }
    gui_present(c);
}

static void ui_field(struct GuiCanvas* c, struct UiRect r, const char* text, int secret, int focused) {
    gui_fill_rect(c, r.x, r.y, r.w, r.h, focused ? UI_ACCENT : 24);
    gui_fill_rect(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, UI_PANEL);
    char shown[128];
    usize n = ui_length(text), visible = (usize)(r.w - 20) / 8, j = 0;
    if (visible > sizeof(shown) - 2) visible = sizeof(shown) - 2;
    if (focused && visible) visible--;
    for (usize from = n > visible ? n - visible : 0; from < n; from++)
        shown[j++] = secret ? '*' : text[from];
    if (focused) shown[j++] = '_';
    shown[j] = 0;
    gui_draw_text(c, r.x + 9, r.y + (r.h - 8) / 2, UI_TEXT, shown);
    ez_wipe(shown, sizeof(shown));
}

static void ui_message(struct GuiCanvas* c, int x, int y, int width, const char* message) {
    for (int row = 0; message && *message && row < 2; row++) {
        char line[128];
        int n = 0, limit = width / 8;
        if (limit > 127) limit = 127;
        while (*message && n < limit) line[n++] = *message++;
        line[n] = 0;
        gui_draw_text(c, x, y + row * 16, UI_ERROR, line);
    }
}

static const char* normal_name_error(const char* name) {
    if (!*name) return "Enter a username for every account.";
    if (*name == '_' || ez_equal(name, "root")) return "Choose a normal account name, not root or _system.";
    if (ui_length(name) > 31) return "Usernames must be at most 31 characters.";
    for (; *name; name++)
        if (!((*name >= 'a' && *name <= 'z') || (*name >= '0' && *name <= '9') || *name == '_' || *name == '-'))
            return "Use lowercase letters, digits, - or _ for usernames.";
    return 0;
}

static int guide_input_count(const struct Guide* g) {
    return g->step == GUIDE_USERS ? g->count * 3 : g->step == GUIDE_ROOT ? 2 : 0;
}

static int guide_focus_count(const struct Guide* g) {
    return guide_input_count(g) + (g->step == GUIDE_USERS ? 4 : g->step == GUIDE_WELCOME ? 2 : 3);
}

static void guide_focus(struct Guide* g, const struct UiLayout* l, int focus) {
    int count = guide_focus_count(g);
    g->focus = (focus + count) % count;
    if (g->step == GUIDE_USERS && g->focus < g->count * 3)
        g->page = g->focus / (l->rows * 3);
}

static void guide_clear_secrets(struct Guide* g) {
    for (int i = 0; i < GUIDE_ACCOUNTS; i++) {
        ez_wipe(g->rows[i].password, sizeof(g->rows[i].password));
        ez_wipe(g->rows[i].confirm, sizeof(g->rows[i].confirm));
        g->rows[i].overflow[1] = g->rows[i].overflow[2] = 0;
    }
    ez_wipe(g->root, sizeof(g->root));
    ez_wipe(g->root_overflow, sizeof(g->root_overflow));
}

static void guide_add(struct Guide* g, const struct UiLayout* l) {
    if (g->count >= GUIDE_ACCOUNTS) { g->message = "You can create up to 16 accounts during setup."; return; }
    ez_wipe(&g->rows[g->count], sizeof(g->rows[0]));
    g->count++;
    guide_focus(g, l, (g->count - 1) * 3);
    g->message = 0;
}

static void guide_remove(struct Guide* g, const struct UiLayout* l, int index) {
    if (index < 0 || index >= g->count) return;
    if (g->count == 1) { g->message = "At least one normal account is required."; return; }
    for (int i = index; i + 1 < g->count; i++) g->rows[i] = g->rows[i + 1];
    ez_wipe(&g->rows[--g->count], sizeof(g->rows[0]));
    if (index >= g->count) index = g->count - 1;
    guide_focus(g, l, index * 3);
    g->message = 0;
}

static int guide_validate_users(struct Guide* g, const struct UiLayout* l) {
    if (g->count < 1 || g->count > GUIDE_ACCOUNTS) {
        g->message = "Create between 1 and 16 normal accounts.";
        return -1;
    }
    for (int i = 0; i < g->count; i++) {
        struct GuideRow* r = &g->rows[i];
        const char* error = normal_name_error(r->username);
        int field = 0;
        for (int j = 0; j < 3; j++) if (r->overflow[j]) {
            error = "Input too long. Backspace to remove excess characters."; field = j; break;
        }
        if (!error) for (int j = 0; j < i; j++)
            if (ez_equal(r->username, g->rows[j].username)) error = "Each account needs a different username.";
        if (!error && !*r->password) { error = "Every account needs a password."; field = 1; }
        if (!error && !ez_equal(r->password, r->confirm)) { error = "Account passwords do not match."; field = 2; }
        if (error) {
            g->step = GUIDE_USERS;
            guide_focus(g, l, i * 3 + field);
            g->message = error;
            return -1;
        }
    }
    return 0;
}

static int guide_validate_root(struct Guide* g) {
    const char* error = 0;
    if (g->root_overflow[0] || g->root_overflow[1]) error = "Root password input is too long.";
    else if (!*g->root[0]) error = "A root password is required.";
    else if (!ez_equal(g->root[0], g->root[1])) error = "Root passwords do not match.";
    if (!error) return 0;
    g->step = GUIDE_ROOT; g->focus = 0; g->message = error;
    return -1;
}

static int guide_advance(struct Guide* g, const struct UiLayout* l) {
    g->message = 0;
    if (g->step >= GUIDE_USERS && guide_validate_users(g, l)) return 0;
    if (g->step >= GUIDE_ROOT && guide_validate_root(g)) return 0;
    if (g->step == GUIDE_REVIEW) return 1;
    g->step++; g->focus = 0; g->page = 0;
    return 0;
}

static int guide_action(const struct Guide* g) {
    int field = g->focus - guide_input_count(g);
    if (field < 0) return UI_NEXT;
    if (g->step == GUIDE_USERS) {
        const int actions[] = {UI_ADD, UI_NEXT, UI_BACK, UI_CLI};
        return actions[field];
    }
    if (g->step == GUIDE_WELCOME) return field ? UI_CLI : UI_NEXT;
    const int actions[] = {UI_NEXT, UI_BACK, UI_CLI};
    return actions[field];
}

static int guide_key(struct Guide* g, const struct UiLayout* l, u8 key) {
    if (key == 27) return UI_CLI;
    if (key == '\r' || key == '\n') return guide_action(g);
    if (key == '\t' || key == KEY_DOWN || key == KEY_UP) {
        guide_focus(g, l, g->focus + (key == KEY_UP ? -1 : 1));
        return UI_NONE;
    }
    char* text = 0;
    usize* overflow = 0;
    usize cap = 128;
    if (g->step == GUIDE_USERS && g->focus < g->count * 3) {
        struct GuideRow* r = &g->rows[g->focus / 3];
        int field = g->focus % 3;
        text = field == 0 ? r->username : field == 1 ? r->password : r->confirm;
        overflow = &r->overflow[field];
        cap = field ? 128 : 32;
    } else if (g->step == GUIDE_ROOT && g->focus < 2) {
        text = g->root[g->focus]; overflow = &g->root_overflow[g->focus];
    }
    if (text && key) {
        edit_field(text, cap, overflow, key);
        g->message = *overflow ? "Input too long. Use Backspace to remove excess input." : 0;
    }
    return UI_NONE;
}

static void guide_draw(struct GuiCanvas* c, const struct Guide* g, const struct UiLayout* l) {
    static const char* titles[] = {"Make yourself at home", "Who will use this computer?", "Secure the root account", "Ready to begin"};
    static const char* steps[] = {"1 Welcome", "2 Accounts", "3 Root password", "4 Review"};
    ui_background(c);
    ui_button(c, l->cli, "Use CLI", guide_action(g) == UI_CLI);
    for (int i = 0; i < 4; i++) {
        int x = l->left + i * l->width / 4;
        gui_fill_rect(c, x, 78, l->width / 4 - 8, 3, i <= g->step ? UI_ACCENT : UI_PANEL);
        gui_draw_text(c, x, 92, i == g->step ? UI_TEXT : UI_MUTED, steps[i]);
    }
    ui_large_text(c, l->left, 116, titles[g->step]);
    int inputs = guide_input_count(g);
    if (g->step == GUIDE_WELCOME) {
        gui_draw_text(c, l->left, 174, UI_TEXT, "Set up a private account for each person using SDOS.");
        gui_draw_text(c, l->left, 202, UI_MUTED, "1  Add up to 16 normal user accounts.");
        gui_draw_text(c, l->left, 230, UI_MUTED, "2  Set a separate password for root administration.");
        gui_draw_text(c, l->left, 258, UI_MUTED, "3  Review everything, then create the accounts together.");
        gui_draw_text(c, l->left, 306, UI_ACCENT, "Nothing is saved until you choose Finish.");
    } else if (g->step == GUIDE_USERS) {
        const char* columns[] = {"Username", "Password", "Confirm password"};
        for (int field = 0; field < 3; field++)
            gui_draw_text(c, l->left + field * l->column, 144, UI_MUTED, columns[field]);
        for (int row = 0; row < l->rows && g->page * l->rows + row < g->count; row++) {
            int index = g->page * l->rows + row;
            const struct GuideRow* r = &g->rows[index];
            const char* values[] = {r->username, r->password, r->confirm};
            for (int field = 0; field < 3; field++)
                ui_field(c, guide_field(l, row, field), values[field], field != 0, g->focus == index * 3 + field);
            struct UiRect remove = {l->left + l->width - 32, l->row_y + row * 52, 32, 32};
            ui_button(c, remove, "x", 0);
        }
        ui_button(c, l->add, "+ Add account", g->focus == inputs);
    } else if (g->step == GUIDE_ROOT) {
        gui_draw_text(c, l->left, 170, UI_MUTED, "Root is for administration, not your everyday session.");
        gui_draw_text(c, l->left, 206, UI_TEXT, "Root password");
        ui_field(c, (struct UiRect){l->left, 224, l->width, 34}, g->root[0], 1, g->focus == 0);
        gui_draw_text(c, l->left, 278, UI_TEXT, "Confirm root password");
        ui_field(c, (struct UiRect){l->left, 296, l->width, 34}, g->root[1], 1, g->focus == 1);
    } else {
        gui_draw_text(c, l->left, 146, UI_MUTED, "Normal accounts with canlogin access:");
        for (int row = 0; row < l->rows && g->page * l->rows + row < g->count; row++) {
            int index = g->page * l->rows + row;
            gui_fill_rect(c, l->left, l->row_y + row * 52, l->width, 38, UI_PANEL);
            gui_draw_text(c, l->left + 12, l->row_y + row * 52 + 14, UI_TEXT, g->rows[index].username);
            gui_draw_text(c, l->left + l->width - 144, l->row_y + row * 52 + 14, UI_MUTED, "Password set");
        }
        gui_draw_text(c, l->left, l->h - 130, UI_ACCENT, "Root password: ready");
    }
    if (g->step == GUIDE_USERS || g->step == GUIDE_REVIEW) {
        char number[12], caption[40] = "Page ";
        ui_number(number, (unsigned)g->page + 1); ez_copy(caption + 5, number, sizeof(caption) - 5);
        usize n = ui_length(caption); ez_copy(caption + n, " / ", sizeof(caption) - n);
        n = ui_length(caption); ui_number(number, (unsigned)(g->count + l->rows - 1) / l->rows);
        ez_copy(caption + n, number, sizeof(caption) - n);
        gui_draw_text(c, l->left + l->width - 250, l->h - 130, UI_MUTED, caption);
        ui_button(c, l->prev_page, "Prev", 0);
        ui_button(c, l->next_page, "Next", 0);
    }
    if (g->step != GUIDE_WELCOME)
        ui_button(c, l->back, "Back", g->focus >= inputs && guide_action(g) == UI_BACK);
    ui_button(c, l->next, g->step == GUIDE_REVIEW ? "Finish" : "Continue", 1);
    ui_message(c, l->left, l->h - 102, l->width, g->message);
    gui_draw_text(c, l->left, l->h - 22, UI_MUTED, "Tab: next control   Enter: continue   Esc: CLI");
    gui_present(c);
}

static int guide_click(struct Guide* g, const struct UiLayout* l, int x, int y) {
    if (ui_hit(x, y, l->cli)) return UI_CLI;
    if (ui_hit(x, y, l->next)) return UI_NEXT;
    if (g->step != GUIDE_WELCOME && ui_hit(x, y, l->back)) return UI_BACK;
    if (g->step == GUIDE_USERS || g->step == GUIDE_REVIEW) {
        int old_page = g->page;
        if (ui_hit(x, y, l->prev_page) && g->page > 0) g->page--;
        if (ui_hit(x, y, l->next_page) && (g->page + 1) * l->rows < g->count) g->page++;
        if (g->step == GUIDE_USERS && old_page != g->page) g->focus = g->page * l->rows * 3;
    }
    if (g->step == GUIDE_USERS) {
        if (ui_hit(x, y, l->add)) return UI_ADD;
        for (int row = 0; row < l->rows && g->page * l->rows + row < g->count; row++) {
            int index = g->page * l->rows + row;
            for (int field = 0; field < 3; field++)
                if (ui_hit(x, y, guide_field(l, row, field))) g->focus = index * 3 + field;
            if (ui_hit(x, y, (struct UiRect){l->left + l->width - 32, l->row_y + row * 52, 32, 32})) {
                guide_remove(g, l, index); break;
            }
        }
    } else if (g->step == GUIDE_ROOT) {
        if (ui_hit(x, y, (struct UiRect){l->left, 224, l->width, 34})) g->focus = 0;
        if (ui_hit(x, y, (struct UiRect){l->left, 296, l->width, 34})) g->focus = 1;
    }
    return UI_NONE;
}

/* Batch setup must be atomic in the kernel. The UI never loops USER_SETUP. */
static int guide_commit(const struct KernelApi* a, struct Guide* g, struct Form* f,
                        const struct UiLayout* l) {
    if (guide_validate_users(g, l) || guide_validate_root(g)) return 0;
    struct UserSetupBatch* batch = a->mem_alloc && a->mem_free ? a->mem_alloc(sizeof(*batch)) : 0;
    if (!batch) { g->message = "Not enough memory to save setup. Please try again."; return 0; }
    ez_wipe(batch, sizeof(*batch));
    batch->size = sizeof(*batch); batch->count = (u32)g->count;
    ez_copy(batch->root_password, g->root[0], sizeof(batch->root_password));
    for (int i = 0; i < g->count; i++) {
        ez_copy(batch->accounts[i].username, g->rows[i].username, sizeof(batch->accounts[i].username));
        ez_copy(batch->accounts[i].password, g->rows[i].password, sizeof(batch->accounts[i].password));
    }
    int rc = a->user_control(USER_SETUP_BATCH, (const struct UserRequest*)batch, 0, 0);
    ez_wipe(batch, sizeof(*batch));
    a->mem_free(batch);
    if (!rc) {
        ez_copy(f->value[0], g->rows[0].username, sizeof(f->value[0]));
        ez_copy(f->value[1], g->rows[0].password, sizeof(f->value[1]));
        f->setup = 0;
        guide_clear_secrets(g);
        return 1;
    }
    if (rc == USER_DENIED && configured(a)) {
        guide_clear_secrets(g);
        clear_passwords(f);
        f->setup = 0;
        f->message = "Setup is already complete. Sign in to an existing account.";
        return 2;
    }
    /* A failed atomic batch can be corrected/retried without losing form input.
       Secrets are still wiped on success, CLI fallback, or GUI teardown. */
    if (rc == USER_EXISTS) { g->step = GUIDE_USERS; g->page = 0; g->focus = 0; }
    g->message = rc == USER_EXISTS ? "An account/home already exists. Choose another username." :
                 "Setup was not saved. Check names and storage, then try Finish again.";
    return 0;
}

static int list_accounts(const struct KernelApi* a, char accounts[32][32]) {
    struct UserRequest request = {0};
    struct UserInfo user;
    int count = 0;
    while (count < 32 && !a->user_control(USER_LIST, &request, &user, sizeof(user))) {
        if (!user.locked && member(user.groups, "canlogin")) ez_copy(accounts[count++], user.name, 32);
        request.index++;
    }
    return count;
}

static void login_select(struct Form* f, const char* username) {
    ez_copy(f->value[0], username, sizeof(f->value[0]));
    f->overflow[0] = 0;
    clear_passwords(f);
    f->focus = 1; f->message = 0;
}

static struct UiRect login_list(const struct UiLayout* l, int count, int page) {
    int visible = count - page * l->login_rows;
    if (visible < 0) visible = 0;
    if (visible > l->login_rows) visible = l->login_rows;
    return (struct UiRect){l->accounts.x, l->h - 72 - visible * 34, l->accounts.w, visible * 34};
}

static struct UiRect login_account(const struct UiLayout* l, int count, int page, int row) {
    struct UiRect list = login_list(l, count, page);
    return (struct UiRect){list.x, list.y + row * 34, list.w, 28};
}

static struct UiRect login_submit(const struct UiLayout* l) {
    return (struct UiRect){l->w / 2 - 144, l->h / 2 + 62, 288, 34};
}

static void login_draw(struct GuiCanvas* c, struct Form* f, const char names[32][32],
                        int count, int page, const struct UiLayout* l) {
    ui_background(c);
    ui_button(c, l->cli, "Use CLI", f->focus == 3);
    gui_fill_rect(c, l->w / 2 - 30, l->h / 2 - 112, 60, 60, UI_PANEL);
    gui_fill_rect(c, l->w / 2 - 10, l->h / 2 - 100, 20, 18, UI_ACCENT);
    gui_fill_rect(c, l->w / 2 - 20, l->h / 2 - 76, 40, 14, UI_ACCENT);
    const char* selected = *f->value[0] ? f->value[0] : "Choose an account";
    int width = (int)ui_length(selected) * 8;
    if (width <= 144) ui_large_text(c, (l->w - width * 2) / 2, l->h / 2 - 30, selected);
    else gui_draw_text(c, (l->w - width) / 2, l->h / 2 - 26, UI_TEXT, selected);
    ui_field(c, l->password, f->value[1], 1, f->focus == 1);
    if (!*f->value[1] && f->focus != 1)
        gui_draw_text(c, l->password.x + 12, l->password.y + 13, UI_MUTED, "Password");
    ui_button(c, login_submit(l), "Sign in", f->focus == 2 || f->focus == 1);
    ui_message(c, l->password.x, l->h / 2 + 112, l->password.w, f->message);
    struct UiRect list = login_list(l, count, page);
    gui_draw_text(c, list.x, list.y - 20, UI_MUTED, "ACCOUNTS");
    for (int row = 0; row < l->login_rows && page * l->login_rows + row < count; row++) {
        const char* name = names[page * l->login_rows + row];
        char label[16]; ez_copy(label, name, sizeof(label));
        if (ui_length(name) > 15) label[12] = label[13] = label[14] = '.';
        ui_button(c, login_account(l, count, page, row), label, ez_equal(f->value[0], name));
    }
    if (!count) gui_draw_text(c, list.x, list.y, UI_MUTED, "No accounts");
    if (count > l->login_rows) {
        ui_button(c, (struct UiRect){24, l->h - 62, 68, 28}, "Prev", 0);
        ui_button(c, (struct UiRect){100, l->h - 62, 68, 28}, "Next", 0);
    }
    gui_draw_text(c, l->w / 2 - 144, l->h - 40, UI_MUTED, "Enter: sign in   Esc: CLI");
    gui_present(c);
}

/* 1 = credentials submitted, 2 = return to login, 0 = CLI, -1 = teardown failed. */
static int gui_form(const struct KernelApi* a, struct Form* f) {
    if (!a->window_surface || !a->window_region || !a->window_present) return 0;
    if (connect_gui(a)) return close_gui(a) ? -1 : 0;
    /* A shell surface spans the desktop; a normal client is fixed at 520x380. */
    if (a->desktop_start(DESKTOP_SHELL)) return close_gui(a) ? -1 : 0;
    struct GuiCanvas canvas;
    gui_canvas_init(&canvas, a, FORM_WIDTH, FORM_HEIGHT);
    if (!canvas.managed || !canvas.fb || !canvas.current_fb ||
        canvas.view_w < FORM_WIDTH || canvas.view_h < FORM_HEIGHT) {
        gui_canvas_close(&canvas);
        return close_gui(a) ? -1 : 0;
    }
    struct UiLayout layout = ui_layout(canvas.view_w, canvas.view_h);
    struct Guide guide = {.count = 1};
    char accounts[32][32] = {{0}};
    int count = f->setup ? 0 : list_accounts(a, accounts);
    int selected = 0, page = 0, dirty = 1, result = 0, setup_complete = 0;
    if (!f->setup && count) {
        if (!*f->value[0] && ez_equal(accounts[0], "root") && count > 1) selected = 1;
        for (int i = 0; i < count; i++) if (ez_equal(f->value[0], accounts[i])) selected = i;
        const char* message = f->message;
        login_select(f, accounts[selected]); f->message = message;
        page = selected / layout.login_rows;
    }
    u8 previous = 0;
    struct GuiMouseInput mouse;
    if (!gui_mouse_sample(&canvas, a, 0, &mouse)) previous = mouse.buttons;
    while (a->desktop_start(DESKTOP_STATUS) > 0 && a->desktop_start(DESKTOP_EXIT_PENDING) == 0) {
        if (dirty) {
            if (setup_complete) guide_status_draw(&canvas, &layout, 1);
            else if (f->setup) guide_draw(&canvas, &guide, &layout);
            else login_draw(&canvas, f, accounts, count, page, &layout);
            dirty = 0;
        }
        u8 key = form_key(f, (u8)a->read_char_nonblock());
        int action = UI_NONE;
        if (setup_complete) {
            if (key == '\r' || key == '\n' || key == ' ') action = UI_NEXT;
        } else if (f->setup) action = guide_key(&guide, &layout, key);
        else if (key == 27) action = UI_CLI;
        else if (key == '\r' || key == '\n') {
            if (f->focus == 3) action = UI_CLI;
            else if (f->focus == 0) f->focus = 1;
            else if (count) action = UI_NEXT;
        } else if ((key == KEY_UP || key == KEY_DOWN) && f->focus == 0 && count) {
            selected = (selected + count + (key == KEY_UP ? -1 : 1)) % count;
            login_select(f, accounts[selected]); f->focus = 0;
            page = selected / layout.login_rows;
        } else if (key == '\t') f->focus = (f->focus + 1) % 4;
        else if (key && f->focus == 1) {
            edit_field(f->value[1], sizeof(f->value[1]), &f->overflow[1], key);
            f->message = f->overflow[1] ? "Password too long. Use Backspace." : 0;
        }
        if (key) dirty = 1;
        if (!gui_mouse_sample(&canvas, a, previous, &mouse)) {
            if (mouse.left_pressed) {
                int x = mouse.view_x, y = mouse.view_y;
                if (setup_complete) {
                    if (ui_hit(x, y, guide_continue(&layout))) action = UI_NEXT;
                } else if (f->setup) action = guide_click(&guide, &layout, x, y);
                else {
                    if (ui_hit(x, y, layout.cli)) action = UI_CLI;
                    if (ui_hit(x, y, layout.password)) f->focus = 1;
                    if (ui_hit(x, y, login_submit(&layout)) && count) action = UI_NEXT;
                    for (int row = 0; row < layout.login_rows && page * layout.login_rows + row < count; row++)
                        if (ui_hit(x, y, login_account(&layout, count, page, row))) {
                            selected = page * layout.login_rows + row;
                            login_select(f, accounts[selected]);
                        }
                    if (count > layout.login_rows) {
                        if (ui_hit(x, y, (struct UiRect){24, layout.h - 62, 68, 28}) && page > 0) page--;
                        if (ui_hit(x, y, (struct UiRect){100, layout.h - 62, 68, 28}) && (page + 1) * layout.login_rows < count) page++;
                    }
                }
                dirty = 1;
            }
            previous = mouse.buttons;
        }
        if (setup_complete) {
            if (action == UI_NEXT) { result = 2; break; }
            a->yield();
            continue;
        }
        if (action == UI_CLI) break;
        if (f->setup) {
            if (action == UI_ADD) guide_add(&guide, &layout);
            if (action == UI_BACK && guide.step > GUIDE_WELCOME) {
                guide.step--; guide.focus = 0; guide.page = 0; guide.message = 0;
            }
            if (action == UI_NEXT && guide_advance(&guide, &layout)) {
                guide_status_draw(&canvas, &layout, 0);
                /* Let the window manager show progress before password hashing. */
                a->yield();
                int committed = guide_commit(a, &guide, f, &layout);
                if (committed == 2) { result = 2; break; }
                if (committed == 1) {
                    clear_passwords(f);
                    f->message = 0;
                    setup_complete = 1;
                }
            }
        } else if (action == UI_NEXT) { result = 1; break; }
        if (action != UI_NONE) dirty = 1;
        a->yield();
    }
    if (setup_complete) result = 2;
    ez_wipe(&guide, sizeof(guide));
    gui_clear(&canvas, UI_BG); gui_present(&canvas); gui_canvas_close(&canvas);
    if (result != 1) clear_passwords(f);
    return close_gui(a) ? -1 : result;
}

#endif
