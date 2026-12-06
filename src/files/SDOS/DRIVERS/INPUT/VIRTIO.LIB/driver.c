#include "virtio_mmio.h"
#include "user_api.h"
struct InputEvent {u16 type,code;u32 value;};
struct InputDevice {
    struct VirtQueue events,status;
    struct InputEvent buffers[VQ_SIZE];
    int keyboard,pointer,absolute;
    int minimum[2],maximum[2],axis[2];
    u8 buttons;
};
static struct InputDevice devices[8];
static unsigned device_count,key_read,key_write,mouse_read,mouse_write;
static char key_queue[128];
static struct MouseState mouse_queue[64],mouse={320,240,0,0,0};
static int max_x=639,max_y=479;
static u8 held[256];static int caps;
static u8 hid_held[SD_KEY_COUNT];
static struct KeyboardEvent raw_queue[128];
static unsigned raw_read,raw_write;
static int captured;
static unsigned modifiers(void) {
    return (held[42]?1U:0U)|(held[54]?2U:0U)|(held[29]?64U:0U)|(held[97]?128U:0U)|
        (held[56]?256U:0U)|(held[100]?512U:0U)|(held[125]?1024U:0U)|(held[126]?2048U:0U)|(caps?8192U:0U);
}
static unsigned hid_code(unsigned code) {
    static const u8 map[89]={0,41,30,31,32,33,34,35,36,37,38,39,45,46,42,43,
        20,26,8,21,23,28,24,12,18,19,47,48,40,224,4,22,7,9,10,11,13,14,15,51,52,53,225,49,
        29,27,6,25,5,17,16,54,55,56,229,85,226,44,57,58,59,60,61,62,63,64,65,66,67,83,71,
        95,96,97,86,92,93,94,87,89,90,91,98,99,0,0,100,68,69};
    if(code<89)return map[code];
    switch(code){case 96:return 88;case 97:return 228;case 98:return 84;case 99:return 70;
        case 100:return 230;case 102:return 74;case 103:return 82;case 104:return 75;
        case 105:return 80;case 106:return 79;case 107:return 77;case 108:return 81;
        case 109:return 78;case 110:return 73;case 111:return 76;case 119:return 72;
        case 125:return 227;case 126:return 231;case 127:return 101;default:return 0;}
}
static int capability(volatile u8* config,int type,int code) {
    config[0]=0x11;config[1]=(u8)type;virt_barrier();
    return code/8<config[2] && (config[8+code/8]&(1U<<(code%8)));
}
static u32 config_word(volatile u8* p) {return p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
/* Each call adds one device. Keyboard and tablet have distinct MMIO queues. */
int input_init(u32 mmio) {
    if(device_count==8 || virt_begin(mmio,18))return -1;
    struct InputDevice* d=&devices[device_count];
    volatile u8* config=(volatile u8*)(usize)(mmio+0x100);
    d->keyboard=capability(config,1,28);
    d->absolute=capability(config,3,0)&&capability(config,3,1);
    d->pointer=d->absolute||(capability(config,2,0)&&capability(config,2,1));
    if(!d->keyboard&&!d->pointer)return -1;
    if(d->absolute)for(int axis=0;axis<2;axis++) {
        config[0]=0x12;config[1]=(u8)axis;virt_barrier();
        if(config[2]<20)return -1;
        d->minimum[axis]=(int)config_word(config+8);d->maximum[axis]=(int)config_word(config+12);
        if(d->minimum[axis]<0 || d->maximum[axis]<=d->minimum[axis] || d->maximum[axis]>65535)return -1;
        d->axis[axis]=d->minimum[axis]+(d->maximum[axis]-d->minimum[axis])/2;
    }
    if(virt_queue(&d->events,mmio,0)||virt_queue(&d->status,mmio,1))return -1;
    for(u16 i=0;i<VQ_SIZE;i++){virt_desc(&d->events,i,&d->buffers[i],8,2,0);virt_offer(&d->events,i);}
    d->events.regs[0x70/4]=15;virt_notify(&d->events);device_count++;return d->keyboard?0:1;
}
static char translate(struct InputEvent e) {
    static const char keys[128]={[1]=27,[2]='1',[3]='2',[4]='3',[5]='4',[6]='5',[7]='6',[8]='7',[9]='8',[10]='9',[11]='0',
      [12]='-',[13]='=',[14]='\b',[15]='\t',[16]='q',[17]='w',[18]='e',[19]='r',[20]='t',[21]='y',[22]='u',[23]='i',[24]='o',[25]='p',
      [26]='[',[27]=']',[28]='\n',[30]='a',[31]='s',[32]='d',[33]='f',[34]='g',[35]='h',[36]='j',[37]='k',[38]='l',[39]=';',[40]='\'',
      [41]='`',[43]='\\',[44]='z',[45]='x',[46]='c',[47]='v',[48]='b',[49]='n',[50]='m',[51]=',',[52]='.',[53]='/',[57]=' '};
    static const char shifted[128]={[2]='!',[3]='@',[4]='#',[5]='$',[6]='%',[7]='^',[8]='&',[9]='*',[10]='(',[11]=')',[12]='_',[13]='+',
      [26]='{',[27]='}',[39]=':',[40]='"',[41]='~',[43]='|',[51]='<',[52]='>',[53]='?'};
        if(e.type!=1||e.code>=256)return 0;
        held[e.code]=e.value!=0;if(!e.value)return 0;
        if(e.code==58){if(e.value==1)caps=!caps;return 0;}
        if(e.code==103)return 1;if(e.code==108)return 2;if(e.code==105)return 3;if(e.code==106)return 4;
        if(e.code>=128)return 0;
        char c=keys[e.code];int shift=held[42]||held[54];
        if(c>='a'&&c<='z') {
            if(held[29]||held[97])return (char)(c-'a'+1);
            if(shift!=caps)c-=32;
        }else if(shift&&shifted[e.code])c=shifted[e.code];
        return c;
}
static int clamp(int value,int max){return value<0?0:(value>max?max:value);}
static void poll(void) {
    for(unsigned dev=0;dev<device_count;dev++) {
        struct InputDevice* d=&devices[dev];
        for(unsigned n=0;n<VQ_SIZE;n++) {
            u32 id,len;if(virt_pop(&d->events,&id,&len)<=0)break;
            struct InputEvent e=d->buffers[id];virt_offer(&d->events,(u16)id);virt_notify(&d->events);
            if(len!=8)continue;
            if(d->keyboard) {
                char c=translate(e);
                if(e.type==1&&e.code<256) {
                    unsigned scan=hid_code(e.code);
                    if(scan) {
                        unsigned repeat=e.value!=0&&hid_held[scan];hid_held[scan]=e.value!=0;
                        if(captured) {
                            if(raw_write-raw_read==128)raw_read++;
                            unsigned text=(u8)c;if(scan>=74&&scan<=82)text=0;
                            if(text=='\n')text='\r';
                            raw_queue[raw_write++%128]=(struct KeyboardEvent){e.value?SD_KEY_DOWN:SD_KEY_UP,scan,
                                (unsigned)sd_keycode((int)scan),modifiers(),repeat,text};
                        }
                    }
                }
                if(!captured&&c&&key_write-key_read<sizeof(key_queue))key_queue[key_write++%sizeof(key_queue)]=c;
            }
            if(!d->pointer)continue;
            if(e.type==3&&e.code<2)d->axis[e.code]=(int)e.value;
            if(e.type==2&&e.code<2)d->axis[e.code]+=(int)e.value;
            if(e.type==1&&e.code>=0x110&&e.code<=0x112) {
                u8 bit=(u8)(1U<<(e.code-0x110));
                if(e.value)d->buttons|=bit;else d->buttons&=(u8)~bit;
            }
            if(e.type==0&&e.code==0) {
                struct MouseState next=mouse;
                int* coords[2]={&next.x,&next.y};int limits[2]={max_x,max_y};
                for(int a=0;a<2;a++) {
                    int v=d->axis[a];
                    if(d->absolute) {v=clamp(v-d->minimum[a],d->maximum[a]-d->minimum[a]);v=v*limits[a]/(d->maximum[a]-d->minimum[a]);}
                    else{v+=*coords[a];d->axis[a]=0;}
                    *coords[a]=clamp(v,limits[a]);
                }
                next.dx=next.x-mouse.x;next.dy=next.y-mouse.y;next.buttons=d->buttons;
                /* Keep button edges, not just the final button state. */
                if(next.dx||next.dy||next.buttons!=mouse.buttons) {
                    if(mouse_write-mouse_read==64)mouse_read++;
                    mouse_queue[mouse_write++%64]=next;mouse=next;
                }
            }
        }
    }
}
char input_read_char(void){poll();return key_read==key_write?0:key_queue[key_read++%sizeof(key_queue)];}
int input_mouse_state(struct MouseState* out) {
    if(!out)return -1;poll();
    if(mouse_read!=mouse_write)*out=mouse_queue[mouse_read++%64];
    else{*out=mouse;out->dx=out->dy=0;}
    return 0;
}
void input_set_bounds(int x,int y) {
    if(x<1||y<1||x>16383||y>16383)return;
    max_x=x;max_y=y;mouse.x=clamp(mouse.x,x);mouse.y=clamp(mouse.y,y);
    mouse_read=mouse_write;
}
int input_capture(int enabled){poll();captured=enabled!=0;raw_read=raw_write;key_read=key_write;return 0;}
int input_read_event(struct KeyboardEvent* out) {
    if(!out||!captured)return -1;poll();if(raw_read==raw_write)return 0;
    *out=raw_queue[raw_read++%128];return 1;
}
int input_get_state(u8* out,usize size,u32* mods) {
    if(!out||size<SD_KEY_COUNT||!captured)return -1;poll();
    for(usize i=0;i<SD_KEY_COUNT;i++)out[i]=hid_held[i];if(mods)*mods=modifiers();return 0;
}
