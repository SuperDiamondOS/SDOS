#include "sdvm.h"

int vm_keyboard_open(struct Vm* v) {
    const struct KernelApi* a=v->api;
    if(!a->keyboard_capture||!a->keyboard_read_event)return 1;
    if(a->keyboard_capture(1)){
        v->failure="Keyboard is already captured by another application.";
        return 0;
    }
    v->key_capture=1;
    return 1;
}
void vm_keyboard_close(struct Vm* v) {
    if(v->key_capture){v->api->keyboard_capture(0);v->key_capture=0;}
}
int vm_keyboard_poll(struct Vm* v) {
    const struct KernelApi* a=v->api;
    if(!v->key_capture)return a->read_char_nonblock?(u8)a->read_char_nonblock():0;
    struct KeyboardEvent e;
    for(unsigned i=0;i<64&&a->keyboard_read_event(&e)>0;i++){
        if(e.type!=SD_KEY_DOWN)continue;
        /* The modifier snapshot belongs to this event, even after a quick
           press/release. Left Ctrl must not activate the host escape chord. */
        if(e.scancode==41&&(e.modifiers&128U))return -1;
        if(e.text&&e.text<256)return (int)e.text;
        switch(e.scancode){
            case 41:return 27;
            case 82:return KEY_UP;
            case 81:return KEY_DOWN;
            case 80:return KEY_LEFT;
            case 79:return KEY_RIGHT;
            case 88:return '\r';
            case 76:return 127;
        }
    }
    return 0;
}
