#include "mouse.h"
#include "usb_input.h"

#define PS2_WAIT_LIMIT 10000U
#define MOUSE_PACKET_MAX 4

static int g_initialized = 0;
static int g_available = 0;
static int g_init_attempts = 0;
static int g_x = 160;
static int g_y = 100;
static int g_dx = 0;
static int g_dy = 0;
static u8 g_buttons = 0;
static u8 g_ps2_buttons, g_usb_buttons;
static int g_usb_available;
static u8 g_packet[MOUSE_PACKET_MAX];
static int g_packet_index = 0;
static int g_packet_size = 3;
static int g_max_x = 319;
static int g_max_y = 199;

#ifdef SDOS_MOUSE_TEST
extern void mouse_test_outb(u16 port, u8 value);
extern u8 mouse_test_inb(u16 port);
#define outb mouse_test_outb
#define inb mouse_test_inb
#else
static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
#endif

static int wait_input_clear(void) {
    usize i;
    for (i = 0; i < PS2_WAIT_LIMIT; i++) {
        if ((inb(0x64) & 0x02U) == 0U) {
            return 1;
        }
    }
    return 0;
}

static int wait_output_full(void) {
    usize i;
    for (i = 0; i < PS2_WAIT_LIMIT; i++) {
        if ((inb(0x64) & 0x01U) != 0U) {
            return 1;
        }
    }
    return 0;
}

static void flush_output(void) {
    usize guard = 0;
    while ((inb(0x64) & 0x01U) != 0U && guard < 128U) {
        (void)inb(0x60);
        guard++;
    }
}

static int send_controller_command(u8 command) {
    if (!wait_input_clear()) {
        return 0;
    }
    outb(0x64, command);
    return 1;
}

static int read_controller_config(u8* out_config) {
    if (!out_config || !send_controller_command(0x20U) || !wait_output_full()) {
        return 0;
    }
    *out_config = inb(0x60);
    return 1;
}

static int write_controller_config(u8 config) {
    if (!send_controller_command(0x60U) || !wait_input_clear()) {
        return 0;
    }
    outb(0x60, config);
    return 1;
}

static int ps2_mouse_send_cmd(u8 value) {
    usize i;

    if (!wait_input_clear()) {
        return 0;
    }
    outb(0x64, 0xD4U);
    if (!wait_input_clear()) {
        return 0;
    }
    outb(0x60, value);
    for (i = 0; i < PS2_WAIT_LIMIT; i++) {
        u8 status;
        if ((inb(0x64) & 0x01U) == 0U) {
            continue;
        }
        status = inb(0x64);
        if ((status & 0x20U) != 0U) {
            return inb(0x60) == 0xFAU;
        }
        /* A keyboard byte is not the mouse response. Consume it and keep
           waiting so one queued key cannot break mouse initialization. */
        (void)inb(0x60);
    }
    return 0;
}

static void clamp_position(void) {
    if (g_x < 0) {
        g_x = 0;
    }
    if (g_y < 0) {
        g_y = 0;
    }
    if (g_x > g_max_x) {
        g_x = g_max_x;
    }
    if (g_y > g_max_y) {
        g_y = g_max_y;
    }
}

static void reset_state(void) {
    g_packet_index = 0;
    g_buttons = 0;
    g_dx = 0;
    g_dy = 0;
    g_x = (g_max_x + 1) / 2;
    g_y = (g_max_y + 1) / 2;
    clamp_position();
}

static void process_mouse_byte(u8 data) {
    int dx;
    int dy;
    u8 first;

    if (!g_available) {
        return;
    }
    /* Bit 3 is always set in the first byte of a standard PS/2 packet. */
    if (g_packet_index == 0 && (data & 0x08U) == 0U) {
        return;
    }

    g_packet[g_packet_index++] = data;
    if (g_packet_index < g_packet_size) {
        return;
    }
    g_packet_index = 0;

    first = g_packet[0];
    if ((first & 0xC0U) != 0U) {
        return;
    }

    dx = (int)g_packet[1] - ((first & 0x10U) ? 256 : 0);
    dy = (int)g_packet[2] - ((first & 0x20U) ? 256 : 0);
    g_dx += dx;
    g_dy -= dy;
    g_x += dx;
    g_y -= dy;
    g_ps2_buttons = (u8)(first & 0x07U);
    g_buttons = g_ps2_buttons | g_usb_buttons;
    clamp_position();
}

int mouse_driver_init(void) {
    u8 config;
    usb_input_poll();

    if (g_initialized) {
        return (g_available || g_usb_available) ? 0 : -1;
    }
    if (g_init_attempts >= 3) {
        return g_usb_available ? 0 : -1;
    }
    g_init_attempts++;

    /* Quiesce both channels so a queued scan byte cannot be mistaken for
       the command byte. Our keyboard decoders require translated set 1. */
    if (!send_controller_command(0xADU) || !send_controller_command(0xA7U)) {
        send_controller_command(0xAEU);
        return g_usb_available ? 0 : -1;
    }
    flush_output();
    if (!read_controller_config(&config)) {
        send_controller_command(0xAEU);
        send_controller_command(0xA8U);
        return g_usb_available ? 0 : -1;
    }

    config = (u8)((config & (u8)~0x30U) | 0x42U);
    if (!write_controller_config(config)) {
        send_controller_command(0xAEU);
        send_controller_command(0xA8U);
        return g_usb_available ? 0 : -1;
    }

    /* Some i8042 implementations leave the keyboard channel disabled while
       the OS is polling both ports. Re-enable it after changing the config. */
    if (!send_controller_command(0xAEU)) {
        return g_usb_available ? 0 : -1;
    }
    if (!send_controller_command(0xA8U)) {
        return g_usb_available ? 0 : -1;
    }

    if (!ps2_mouse_send_cmd(0xF6U)) {
        return g_usb_available ? 0 : -1;
    }

    /* Use the universally supported packet format. IntelliMouse wheel data
       is optional; movement and buttons remain reliable on QEMU and basic
       hardware without trusting an unnegotiated device ID. */
    g_packet_size = 3;

    if (!ps2_mouse_send_cmd(0xF4U)) {
        return g_usb_available ? 0 : -1;
    }

    g_initialized = 1;
    g_available = 1;
    if (!g_usb_available) reset_state();
    return 0;
}

/* Is there more for mouse_driver_read_input()? poll: ask the USB devices too. */
int mouse_driver_input_waiting(int poll) {
    if (usb_input_key_waiting() || (inb(0x64) & 0x01U) != 0U) {
        return 1;
    }
    if (!poll) {
        return 0;
    }
    usb_input_poll();
    return usb_input_key_waiting();
}

int mouse_driver_read_input(u8* out_status, u8* out_data) {
    u8 status;

    if (!out_status || !out_data) {
        return MOUSE_INPUT_NONE;
    }
    /* Bytes of USB keyboards look like those of the PS/2 keyboard. */
    if (usb_input_key(out_data)) {
        *out_status = 0x01U;
        return MOUSE_INPUT_KEYBOARD;
    }
    status = inb(0x64);
    if ((status & 0x01U) == 0U) {
        usb_input_poll();
        if (usb_input_key(out_data)) {
            *out_status = 0x01U;
            return MOUSE_INPUT_KEYBOARD;
        }
        return MOUSE_INPUT_NONE;
    }
    *out_status = status;
    *out_data = inb(0x60);
    if ((status & 0x20U) != 0U) {
        process_mouse_byte(*out_data);
        return MOUSE_INPUT_MOUSE;
    }
    return MOUSE_INPUT_KEYBOARD;
}

int mouse_driver_get_state(struct MouseState* out_state) {
    if (!out_state || mouse_driver_init() != 0 || !(g_available||g_usb_available)) {
        return -1;
    }
    out_state->x = g_x;
    out_state->y = g_y;
    out_state->dx = g_dx;
    out_state->dy = g_dy;
    out_state->buttons = g_buttons;
    usb_input_taken();
    g_dx = 0;
    g_dy = 0;

    return 0;
}

void mouse_driver_set_bounds(int max_x, int max_y) {
    if (max_x < 1 || max_y < 1) {
        return;
    }
    g_max_x = max_x;
    g_max_y = max_y;
    if (!g_available) {
        g_init_attempts = 0;
    }
    clamp_position();
}

void mouse_driver_reset_parser(void) {
    g_packet_index = 0;
}

void mouse_driver_usb_event(int dx,int dy,u8 buttons) {
    /* HID relative Y increases downward, unlike the PS/2 wire format. */
    if(dx>32767)dx=32767;
    if(dx< -32767)dx=-32767;
    if(dy>32767)dy=32767;
    if(dy< -32767)dy=-32767;
    g_usb_available=1;g_usb_buttons=buttons&7U;
    g_buttons=g_usb_buttons|g_ps2_buttons;
    g_x+=dx;g_y+=dy;clamp_position();
    g_dx+=dx;g_dy+=dy;
}
