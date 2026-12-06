#include "sdvm.h"

/* Guest-only i8042 keyboard port. No host port I/O or mouse is exposed.
   Protocol references: QEMU hw/input/pckbd.c and hw/input/ps2.c. */
enum { KBD_IRQ=1, KBD_DISABLED=0x10, AUX_DISABLED=0x20, TRANSLATE=0x40 };

static void notify(struct Vm* v) {
    struct VmKeyboard* k=&v->dev.keyboard;
    if(k->count&&(k->command_byte&KBD_IRQ)&&!(k->command_byte&KBD_DISABLED))
        vm_irq_raise(v,1);
}

static int enqueue(struct Vm* v,const u8* bytes,unsigned n,int key) {
    struct VmKeyboard* k=&v->dev.keyboard;
    /* Keep room for command replies; never expose a partial make/break event. */
    unsigned limit=sizeof(k->queue)-(key?8:0);
    if(k->count>limit||n>limit-k->count)return 0;
    for(unsigned i=0;i<n;i++)k->queue[(k->head+k->count+i)%sizeof(k->queue)]=bytes[i];
    k->count+=(u8)n;notify(v);return 1;
}

static int reply(struct Vm* v,u8 byte){return enqueue(v,&byte,1,0);}
static void defaults(struct VmKeyboard* k) {
    k->scan_set=2;k->scanning=0;k->leds=0;k->typematic=0x2b;k->keyboard_pending=0;
}

void vm_ps2_init(struct Vm* v) {
    struct VmKeyboard* k=&v->dev.keyboard;
    vm_zero(k,sizeof(*k));defaults(k);
    k->command_byte=0x34; /* System flag, both ports disabled, IRQs off. */
    k->output_port=1|(v->dev.a20&2);
}

static void keyboard_command(struct Vm* v,u8 data) {
    struct VmKeyboard* k=&v->dev.keyboard;
    if(data==0xff){
        const u8 reset[]={0xfa,0xaa};
        k->head=k->count=0;defaults(k);enqueue(v,reset,sizeof(reset),0);return;
    }
    if(k->keyboard_pending){
        switch(k->keyboard_pending){
        case 0xf0:
            if(!data){
                u8 set=k->scan_set;
                if(k->command_byte&TRANSLATE)set=set==1?0x43:0x41;
                const u8 result[]={0xfa,set};
                if(!enqueue(v,result,sizeof(result),0))return;
            }else if(data==1||data==2){
                if(!reply(v,0xfa))return;
                k->scan_set=data;
            }else {reply(v,0xfe);return;}
            break;
        case 0xed:
            if(!reply(v,0xfa))return;
            k->leds=data&7;break;
        case 0xf3:
            if(!reply(v,0xfa))return;
            k->typematic=data&0x7f;break;
        }
        k->keyboard_pending=0;return;
    }
    switch(data){
    case 0xf2: {
        const u8 id[]={0xfa,0xab,0x83};enqueue(v,id,sizeof(id),0);break;
    }
    case 0xf0:case 0xed:case 0xf3:
        if(reply(v,0xfa))k->keyboard_pending=data;
        break;
    case 0xf4:
        if(reply(v,0xfa))k->scanning=1;
        break;
    case 0xf5:case 0xf6:
        if(reply(v,0xfa))defaults(k); /* F4 explicitly enables this text-input device. */
        break;
    case 0xee:reply(v,0xee);break;
    default:reply(v,0xfe);break;
    }
}

u8 vm_ps2_io(struct Vm* v,u16 port,int input,u8 data) {
    struct VmKeyboard* k=&v->dev.keyboard;
    if(port!=0x60&&port!=0x64)return 0xff;
    if(input){
        /* The keyboard-lock input is inactive (bit 4 high). */
        if(port==0x64)return 0x10|(k->count?1:0)|(k->command_byte&4)|(k->last_command?8:0);
        if(!k->count)return 0xff;
        u8 result=k->queue[k->head];
        k->head=(k->head+1)%sizeof(k->queue);k->count--;
        /* The PIC latches edges: reading one byte presents the next byte anew. */
        notify(v);return result;
    }
    k->last_command=port==0x64;
    if(port==0x64){
        k->controller_pending=0;
        switch(data){
        case 0x20:reply(v,k->command_byte);break;
        case 0x60:case 0xd1:case 0xd4:k->controller_pending=data;break;
        case 0xaa:if(reply(v,0x55))k->command_byte|=4;break;
        case 0xab:reply(v,0);break;
        case 0xa7:case 0xa8:k->command_byte|=AUX_DISABLED;break;
        case 0xa9:reply(v,1);break; /* No auxiliary port: interface test fails. */
        case 0xad:k->command_byte|=KBD_DISABLED;break;
        case 0xae:k->command_byte&=~KBD_DISABLED;notify(v);break;
        case 0xd0:reply(v,(k->output_port&~2U)|(v->dev.a20&2));break;
        case 0xdd:v->dev.a20=0;break;
        case 0xdf:v->dev.a20=2;break;
        default:
            if((data&0xf0)==0xf0&&!(data&1))v->stopped=1;
            break;
        }
    }else if(k->controller_pending){
        u8 command=k->controller_pending;k->controller_pending=0;
        if(command==0x60){
            k->command_byte=(data|AUX_DISABLED)&~2U;notify(v);
        }else if(command==0xd1){
            k->output_port=data;v->dev.a20=data&2;
            if(!(data&1))v->stopped=1; /* Stop only this guest, never reset SDOS. */
        }
        /* D4 consumes one byte with no response: an absent mouse cannot ACK. */
    }else keyboard_command(v,data);
    return 0;
}

struct KeyCode {u8 one,two;};
static struct KeyCode ascii_code(u8 c,int* shift,int* extended) {
    static const struct KeyCode letters[]={
        {0x1e,0x1c},{0x30,0x32},{0x2e,0x21},{0x20,0x23},{0x12,0x24},{0x21,0x2b},
        {0x22,0x34},{0x23,0x33},{0x17,0x43},{0x24,0x3b},{0x25,0x42},{0x26,0x4b},
        {0x32,0x3a},{0x31,0x31},{0x18,0x44},{0x19,0x4d},{0x10,0x15},{0x13,0x2d},
        {0x1f,0x1b},{0x14,0x2c},{0x16,0x3c},{0x2f,0x2a},{0x11,0x1d},{0x2d,0x22},
        {0x15,0x35},{0x2c,0x1a}
    };
    static const char plain[]="1234567890-=[]\\;'`,./";
    static const char upper[]="!@#$%^&*()_+{}|:\"~<>?";
    static const struct KeyCode symbols[]={
        {0x02,0x16},{0x03,0x1e},{0x04,0x26},{0x05,0x25},{0x06,0x2e},
        {0x07,0x36},{0x08,0x3d},{0x09,0x3e},{0x0a,0x46},{0x0b,0x45},
        {0x0c,0x4e},{0x0d,0x55},{0x1a,0x54},{0x1b,0x5b},{0x2b,0x5d},
        {0x27,0x4c},{0x28,0x52},{0x29,0x0e},{0x33,0x41},{0x34,0x49},{0x35,0x4a}
    };
    *shift=*extended=0;
    if(c>='A'&&c<='Z'){*shift=1;c+='a'-'A';}
    if(c>='a'&&c<='z')return letters[c-'a'];
    for(unsigned i=0;i<sizeof(plain)-1;i++){
        if(c==(u8)plain[i])return symbols[i];
        if(c==(u8)upper[i]){*shift=1;return symbols[i];}
    }
    switch(c){
    case ' ':return (struct KeyCode){0x39,0x29};
    case '\r':case '\n':return (struct KeyCode){0x1c,0x5a};
    case 27:return (struct KeyCode){0x01,0x76};
    case '\b':case 127:return (struct KeyCode){0x0e,0x66};
    case '\t':return (struct KeyCode){0x0f,0x0d};
    case KEY_UP:*extended=1;return (struct KeyCode){0x48,0x75};
    case KEY_DOWN:*extended=1;return (struct KeyCode){0x50,0x72};
    case KEY_LEFT:*extended=1;return (struct KeyCode){0x4b,0x6b};
    case KEY_RIGHT:*extended=1;return (struct KeyCode){0x4d,0x74};
    default:return (struct KeyCode){0,0};
    }
}

int vm_ps2_key(struct Vm* v,u8 key) {
    struct VmKeyboard* k=&v->dev.keyboard;
    if(!k->scanning||(k->command_byte&KBD_DISABLED))return 0;
    int shift,extended;struct KeyCode code=ascii_code(key,&shift,&extended);
    if(!code.one)return 0;
    int set1=(k->command_byte&TRANSLATE)||k->scan_set==1;
    u8 bytes[8],scan=set1?code.one:code.two;unsigned n=0;
    if(shift)bytes[n++]=set1?0x2a:0x12;
    if(extended)bytes[n++]=0xe0;
    bytes[n++]=scan;
    if(extended)bytes[n++]=0xe0;
    if(!set1)bytes[n++]=0xf0;
    bytes[n++]=set1?(scan|0x80):scan;
    if(shift){if(!set1)bytes[n++]=0xf0;bytes[n++]=set1?0xaa:0x12;}
    enqueue(v,bytes,n,1);
    return 1; /* Queue overflow drops this whole event, never falls back to UART. */
}
