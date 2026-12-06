#ifndef SDOS_KEYBOARD_EVENT_H
#define SDOS_KEYBOARD_EVENT_H
/* USB/HID scancodes and SDL2-compatible keycodes, separate from typed text. */
#define SD_KEY_COUNT 512
#define SD_KEY_SPECIAL 0x40000000
#define SD_KEY_DOWN 1
#define SD_KEY_UP 2
struct KeyboardEvent { unsigned type, scancode, key, modifiers, repeat, text; };
static inline int sd_keycode(int scan) {
    static const char punctuation[] = "\r\033\b\t -=[]\\#;'`,./";
    if(scan>=4 && scan<=29)return 'a'+scan-4;
    if(scan>=30 && scan<=38)return '1'+scan-30;
    if(scan==39)return '0';
    if(scan>=40 && scan<=56)return punctuation[scan-40];
    if(scan==76)return 127;
    return scan>0 && scan<SD_KEY_COUNT?SD_KEY_SPECIAL|scan:0;
}
static inline int sd_key_scancode(int key) {
    if(key&SD_KEY_SPECIAL) {int s=key&~SD_KEY_SPECIAL;return s>0 && s<SD_KEY_COUNT?s:0;}
    for(int s=4;s<=76;s++)if(sd_keycode(s)==key)return s;
    return 0;
}
#endif
