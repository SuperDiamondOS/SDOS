#include "keyboard.h"
void keyboard_reset(struct KeyboardParser* k) {
    unsigned char* p=(unsigned char*)k;
    for(unsigned i=0;i<sizeof(*k);i++)p[i]=0;
}
unsigned keyboard_modifiers(const struct KeyboardParser* k) {
    return (k->held[225]?1U:0U)|(k->held[229]?2U:0U)|
        (k->held[224]?64U:0U)|(k->held[228]?128U:0U)|
        (k->held[226]?256U:0U)|(k->held[230]?512U:0U)|
        (k->held[227]?1024U:0U)|(k->held[231]?2048U:0U)|(k->caps?8192U:0U);
}
static void emit(struct KeyboardParser* k,int scan,int up) {
    if(!scan)return;
    unsigned repeat=!up && k->held[scan];
    if(up && !k->held[scan])return;
    k->held[scan]=!up;
    if(scan==57 && !up && !repeat)k->caps^=1;
    unsigned mods=keyboard_modifiers(k),key=(unsigned)sd_keycode(scan),text=0;
    if(!up && key<128) {
        text=key;
        if(key>='a' && key<='z') {
            if(!!(mods&3)^!!k->caps)text-=32;
            if(mods&192)text=key-'a'+1;
        } else if(mods&3) {
            const char* base="1234567890-=[]\\;'`,./",*shift="!@#$%^&*()_+{}|:\"~<>?";
            for(unsigned i=0;base[i];i++)if(key==(unsigned char)base[i]){text=(unsigned char)shift[i];break;}
        }
    }
    if(k->count==128){k->head=(k->head+1)%128;k->count--;k->lost++;}
    k->queue[(k->head+k->count++)%128]=(struct KeyboardEvent){up?SD_KEY_UP:SD_KEY_DOWN,(unsigned)scan,key,mods,repeat,text};
}
void keyboard_feed(struct KeyboardParser* k,unsigned char byte) {
    static const unsigned char map[128]={
        0,41,30,31,32,33,34,35,36,37,38,39,45,46,42,43,
        20,26,8,21,23,28,24,12,18,19,47,48,40,224,4,22,
        7,9,10,11,13,14,15,51,52,53,225,49,29,27,6,25,
        5,17,16,54,55,56,229,85,226,44,57,58,59,60,61,62,
        63,64,65,66,67,83,71,95,96,97,86,92,93,94,87,89,
        90,91,98,99,0,0,100,68,69
    };
    if(k->pause_bytes){if(!--k->pause_bytes){emit(k,72,0);emit(k,72,1);}return;}
    if(byte==0xE1){k->extended=0;k->pause_bytes=5;return;}
    if(byte==0xE0){k->extended=1;return;}
    unsigned code=byte&127;int scan=map[code];
    if(k->extended) {
        k->extended=0;
        switch(code) {
            case 0x1c:scan=88;break;case 0x1d:scan=228;break;
            case 0x35:scan=84;break;case 0x37:scan=70;break;
            case 0x38:scan=230;break;case 0x47:scan=74;break;
            case 0x48:scan=82;break;case 0x49:scan=75;break;
            case 0x4b:scan=80;break;case 0x4d:scan=79;break;
            case 0x4f:scan=77;break;case 0x50:scan=81;break;
            case 0x51:scan=78;break;case 0x52:scan=73;break;
            case 0x53:scan=76;break;case 0x5b:scan=227;break;
            case 0x5c:scan=231;break;case 0x5d:scan=101;break;
            default:scan=0;break; /* Ignore PrintScreen's fake shifts. */
        }
    }
    emit(k,scan,(byte&128)!=0);
}
int keyboard_pop(struct KeyboardParser* k,struct KeyboardEvent* e) {
    if(!e || !k->count)return 0;
    *e=k->queue[k->head];k->head=(k->head+1)%128;k->count--;return 1;
}
