#include "user_api.h"

#define GRID_W 20
#define GRID_H 12
#define MAX_SNAKE 128
#define TICK_DELAY_START 1200000U
#define TICK_DELAY_MIN 250000U
#define TICK_DELAY_STEP 70000U

static void clear_screen(const struct KernelApi* api) {
    api->clear();
}

static void print_int(const struct KernelApi* api, int value) {
    char buf[16];
    usize pos = 0;
    unsigned int v;

    if (value == 0) {
        api->print("0");
        return;
    }

    if (value < 0) {
        api->print("-");
        v = (unsigned int)(-value);
    } else {
        v = (unsigned int)value;
    }

    while (v > 0 && pos < sizeof(buf)) {
        buf[pos++] = (char)('0' + (v % 10U));
        v /= 10U;
    }

    while (pos > 0) {
        api->put_char(buf[--pos]);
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

static void draw_game(const struct KernelApi* api, const int* sx, const int* sy, int len, int fx, int fy, int score) {
    int x;
    int y;

    clear_screen(api);
    api->print("SNAKE.BIN  Arrows/WASD move  Q quit\n");
    api->print("Score: ");
    print_int(api, score);
    api->print("\n\n");

    for (x = 0; x < GRID_W + 2; x++) {
        api->put_char('#');
    }
    api->put_char('\n');

    for (y = 0; y < GRID_H; y++) {
        api->put_char('#');
        for (x = 0; x < GRID_W; x++) {
            if (x == fx && y == fy) {
                api->put_char('*');
            } else if (x == sx[0] && y == sy[0]) {
                api->put_char('@');
            } else if (is_snake_cell(sx + 1, sy + 1, len - 1, x, y)) {
                api->put_char('o');
            } else {
                api->put_char(' ');
            }
        }
        api->put_char('#');
        api->put_char('\n');
    }

    for (x = 0; x < GRID_W + 2; x++) {
        api->put_char('#');
    }
    api->put_char('\n');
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

static void handle_input(char c, int* dir_x, int* dir_y, int* running) {
    if (c == 'q' || c == 'Q') {
        *running = 0;
    } else if ((c == KEY_UP || c == 'w' || c == 'W') && *dir_y == 0) {
        *dir_x = 0; *dir_y = -1;
    } else if ((c == KEY_DOWN || c == 's' || c == 'S') && *dir_y == 0) {
        *dir_x = 0; *dir_y = 1;
    } else if ((c == KEY_LEFT || c == 'a' || c == 'A') && *dir_x == 0) {
        *dir_x = -1; *dir_y = 0;
    } else if ((c == KEY_RIGHT || c == 'd' || c == 'D') && *dir_x == 0) {
        *dir_x = 1; *dir_y = 0;
    }
}

static void wait_tick(const struct KernelApi* api, unsigned int delay, int* dir_x, int* dir_y, int* running) {
    volatile unsigned int i;

    for (i = 0; i < delay; i++) {
        char c = 0;
        if (api->read_char_nonblock) {
            c = api->read_char_nonblock();
        }
        if (c != 0) {
            handle_input(c, dir_x, dir_y, running);
            if (!*running) {
                return;
            }
        }
    }
}

void app_main(const struct KernelApi* api) {
    int sx[MAX_SNAKE];
    int sy[MAX_SNAKE];
    int len = 3;
    int dir_x = 1;
    int dir_y = 0;
    int fx = 8;
    int fy = 5;
    int score = 0;
    unsigned int seed = 123;
    int running = 1;
    unsigned int move_delay = TICK_DELAY_START;

    sx[0] = 5; sy[0] = 5;
    sx[1] = 4; sy[1] = 5;
    sx[2] = 3; sy[2] = 5;

    while (running) {
        int i;
        int nx;
        int ny;

        draw_game(api, sx, sy, len, fx, fy, score);
        wait_tick(api, move_delay, &dir_x, &dir_y, &running);
        if (!running) {
            break;
        }

        nx = sx[0] + dir_x;
        ny = sy[0] + dir_y;

        if (nx < 0 || nx >= GRID_W || ny < 0 || ny >= GRID_H) {
            running = 0;
            break;
        }

        for (i = 0; i < len; i++) {
            if (sx[i] == nx && sy[i] == ny) {
                running = 0;
                break;
            }
        }
        if (!running) {
            break;
        }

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
            if (move_delay > TICK_DELAY_MIN + TICK_DELAY_STEP) {
                move_delay -= TICK_DELAY_STEP;
            } else {
                move_delay = TICK_DELAY_MIN;
            }
            seed += (unsigned int)(score * 37 + nx * 11 + ny * 19);
            place_food(&fx, &fy, sx, sy, len, seed);
        } else {
            sx[len] = 0;
            sy[len] = 0;
        }
    }

    api->clear();
    api->print("Game over. Score: ");
    print_int(api, score);
    api->print("\n");
}
