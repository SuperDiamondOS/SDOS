#include "gui_common.h"

#define GRID_W 20
#define GRID_H 12
#define MAX_SNAKE 128
#define MOVE_TICKS_START 4U
#define MOVE_TICKS_MIN 1U

static void string_copy(char* dst, const char* src, usize max_len) {
    usize i = 0;
    if (max_len == 0) {
        return;
    }
    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void clamp_window(int* x, int* y, int w, int h, int vw, int vh) {
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
    if (*x + w > vw) {
        *x = vw - w;
    }
    if (*y + h > vh) {
        *y = vh - h;
    }
}

static int is_snake_cell(const int* sx, const int* sy, int len, int x, int y) {
    int i;
    for (i = 0; i < len; i++) {
        if (sx[i] == x && sy[i] == y) {
            return 1;
        }
    }
    return 0;
}

static void place_food(int* fx, int* fy, const int* sx, const int* sy, int len, unsigned int seed) {
    int tries = 0;
    int x = 0;
    int y = 0;

    while (tries < 1024) {
        seed = seed * 1103515245U + 12345U;
        x = (int)((seed >> 8) % GRID_W);
        seed = seed * 1103515245U + 12345U;
        y = (int)((seed >> 8) % GRID_H);
        if (!is_snake_cell(sx, sy, len, x, y)) {
            *fx = x;
            *fy = y;
            return;
        }
        tries++;
    }

    *fx = 0;
    *fy = 0;
}

static const struct KernelApi* clock_api;
static u32 bios_tick_read(void) {return gui_ticks(clock_api);}

static void draw_ui(struct GuiCanvas* c, int wx, int wy, int ww, int wh, const int* sx, const int* sy, int len, int fx, int fy, int score, int game_over, const char* status) {
    int board_x = wx + 12;
    int board_y = wy + 24;
    int cell = 8;
    int board_w = GRID_W * cell;
    int board_h = GRID_H * cell;
    int x;
    int y;
    char score_line[32];
    usize n = 0;
    int s = score;
    char digits[12];
    usize pos = 0;

    gui_clear(c, 0);
    gui_fill_rect(c, 0, 0, c->view_w, c->view_h, 17);
    gui_draw_window(c, wx, wy, ww, wh, "GUI SNAKE");

    gui_fill_rect(c, wx + ww - 12, wy + 4, 8, 8, 124);
    gui_draw_text(c, wx + ww - 10, wy + 4, 231, "X");

    gui_fill_rect(c, board_x - 2, board_y - 2, board_w + 4, board_h + 4, 244);
    gui_fill_rect(c, board_x, board_y, board_w, board_h, 236);

    for (y = 0; y < GRID_H; y++) {
        for (x = 0; x < GRID_W; x++) {
            u8 color = 236;
            if (x == fx && y == fy) {
                color = 196;
            }
            if (is_snake_cell(sx + 1, sy + 1, len - 1, x, y)) {
                color = 34;
            }
            if (x == sx[0] && y == sy[0]) {
                color = 46;
            }
            gui_fill_rect(c, board_x + x * cell, board_y + y * cell, cell - 1, cell - 1, color);
        }
    }

    score_line[n++] = 'S';
    score_line[n++] = 'c';
    score_line[n++] = 'o';
    score_line[n++] = 'r';
    score_line[n++] = 'e';
    score_line[n++] = ':';
    score_line[n++] = ' ';
    if (s == 0) {
        score_line[n++] = '0';
    } else {
        while (s > 0 && pos < sizeof(digits)) {
            digits[pos++] = (char)('0' + (s % 10));
            s /= 10;
        }
        while (pos > 0 && n + 1 < sizeof(score_line)) {
            score_line[n++] = digits[--pos];
        }
    }
    score_line[n] = 0;
    gui_draw_text(c, wx + 8, wy + wh - 18, 151, score_line);
    gui_draw_text(c, wx + 86, wy + wh - 18, 229, "Arrows/WASD move");
    gui_draw_text(c, wx + 8, wy + wh - 10, game_over ? 196 : 229, status);
}

static void handle_input(char key, int* dir_x, int* dir_y, int* running) {
    if (key == 'q' || key == 'Q' || key == 27) {
        *running = 0;
        return;
    }
    if ((key == KEY_UP || key == 'w' || key == 'W') && *dir_y == 0) {
        *dir_x = 0;
        *dir_y = -1;
    } else if ((key == KEY_DOWN || key == 's' || key == 'S') && *dir_y == 0) {
        *dir_x = 0;
        *dir_y = 1;
    } else if ((key == KEY_LEFT || key == 'a' || key == 'A') && *dir_x == 0) {
        *dir_x = -1;
        *dir_y = 0;
    } else if ((key == KEY_RIGHT || key == 'd' || key == 'D') && *dir_x == 0) {
        *dir_x = 1;
        *dir_y = 0;
    }
}

void app_main(const struct KernelApi* api) {
    clock_api=api;
    int sx[MAX_SNAKE];
    int sy[MAX_SNAKE];
    int len = 3;
    int dir_x = 1;
    int dir_y = 0;
    int fx = 8;
    int fy = 5;
    int score = 0;
    unsigned int seed = 123;
    u32 move_delay_ticks = MOVE_TICKS_START;
    u32 next_move_tick = 0;
    u32 frame_fallback = 0;
    int view_w = GUI_DEFAULT_WIDTH;
    int view_h = GUI_DEFAULT_HEIGHT;
    int mouse_x = GUI_DEFAULT_WIDTH / 2;
    int mouse_y = GUI_DEFAULT_HEIGHT / 2;
    int prev_left = 0;
    int running = 1;
    int game_over = 0;
    char status[48];
    struct GuiCanvas canvas;
    int wx = 16;
    int wy = 12;
    int ww;
    int wh;
    int dragging = 0;
    int drag_off_x = 0;
    int drag_off_y = 0;

    if (!api->video_set_mode || !api->mouse_get_state || !api->read_char_nonblock) {
        api->print("GUI SNAKE APIs unavailable.\n");
        return;
    }

    sx[0] = 5; sy[0] = 5;
    sx[1] = 4; sy[1] = 5;
    sx[2] = 3; sy[2] = 5;
    string_copy(status, "Eat food, avoid walls and body.", sizeof(status));

    gui_load_resolution(api, &view_w, &view_h);
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 32;
    wh = canvas.view_h - 24;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
    if (gui_enter_graphics_mode(api, view_w, view_h) != 0) {
        gui_canvas_close(&canvas);
        return;
    }
    gui_canvas_init(&canvas, api, view_w, view_h);
    ww = canvas.view_w - 32;
    wh = canvas.view_h - 24;
    clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
    gui_sync_mouse_bounds(&canvas);
    mouse_x = canvas.screen_w / 2;
    mouse_y = canvas.screen_h / 2;
    next_move_tick = bios_tick_read() + move_delay_ticks;

    while (running) {
        char key = api->read_char_nonblock();
        struct GuiMouseInput mouse_input;

        if (gui_mouse_sample(&canvas, api,
                             prev_left ? MOUSE_BTN_LEFT : 0,
                             &mouse_input) == 0) {
            int rel_x = mouse_input.view_x;
            int rel_y = mouse_input.view_y;
            int left_down = (mouse_input.buttons & MOUSE_BTN_LEFT) != 0;

            mouse_x = mouse_input.screen_x;
            mouse_y = mouse_input.screen_y;

            if (left_down && !prev_left && gui_in_rect(rel_x, rel_y, wx + 2, wy + 2, ww - 4, 12)) {
                dragging = 1;
                drag_off_x = rel_x - wx;
                drag_off_y = rel_y - wy;
            } else if (!left_down) {
                dragging = 0;
            }

            if (dragging) {
                wx = rel_x - drag_off_x;
                wy = rel_y - drag_off_y;
                clamp_window(&wx, &wy, ww, wh, canvas.view_w, canvas.view_h);
            }

            if (left_down && !prev_left && gui_in_rect(rel_x, rel_y, wx + ww - 12, wy + 4, 8, 8)) {
                running = 0;
            }
            prev_left = left_down;
        }

        if (key != 0) {
            handle_input(key, &dir_x, &dir_y, &running);
            if (game_over && (key == '\n' || key == 'r' || key == 'R')) {
                len = 3;
                dir_x = 1;
                dir_y = 0;
                sx[0] = 5; sy[0] = 5;
                sx[1] = 4; sy[1] = 5;
                sx[2] = 3; sy[2] = 5;
                fx = 8; fy = 5;
                score = 0;
                seed = 123;
                move_delay_ticks = MOVE_TICKS_START;
                next_move_tick = bios_tick_read() + move_delay_ticks;
                frame_fallback = 0;
                game_over = 0;
                string_copy(status, "Restarted.", sizeof(status));
            }
        }

        if (running && !game_over) {
            u32 now_tick = bios_tick_read();
            int should_advance = 0;

            if ((int)(now_tick - next_move_tick) >= 0) {
                should_advance = 1;
                next_move_tick = now_tick + move_delay_ticks;
                frame_fallback = 0;
            } else {
                frame_fallback++;
                if (frame_fallback >= 240U) {
                    should_advance = 1;
                    frame_fallback = 0;
                }
            }

            if (should_advance) {
                int i;
                int nx = sx[0] + dir_x;
                int ny = sy[0] + dir_y;

                if (nx < 0 || nx >= GRID_W || ny < 0 || ny >= GRID_H) {
                    game_over = 1;
                    string_copy(status, "Game over. ENTER/R to restart.", sizeof(status));
                } else {
                    for (i = 0; i < len; i++) {
                        if (sx[i] == nx && sy[i] == ny) {
                            game_over = 1;
                            string_copy(status, "Game over. ENTER/R to restart.", sizeof(status));
                            break;
                        }
                    }

                    if (!game_over) {
                        for (i = len; i > 0; i--) {
                            sx[i] = sx[i - 1];
                            sy[i] = sy[i - 1];
                        }
                        sx[0] = nx;
                        sy[0] = ny;

                        if (nx == fx && ny == fy) {
                            if (len < MAX_SNAKE - 1) {
                                len++;
                            }
                            score++;
                            if (move_delay_ticks > MOVE_TICKS_MIN && (score % 3) == 0) {
                                move_delay_ticks--;
                            }
                            seed += (unsigned int)(score * 37 + nx * 11 + ny * 19);
                            place_food(&fx, &fy, sx, sy, len, seed);
                            next_move_tick = now_tick + move_delay_ticks;
                        } else {
                            sx[len] = 0;
                            sy[len] = 0;
                        }
                    }
                }
            }
        }

        draw_ui(&canvas, wx, wy, ww, wh, sx, sy, len, fx, fy, score, game_over, status);
        gui_draw_mouse(&canvas, mouse_x, mouse_y);
        gui_present(&canvas);
        gui_idle(api);
    }
    gui_canvas_close(&canvas);
}
