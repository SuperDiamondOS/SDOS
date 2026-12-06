#include "textdisp.h"
static u16 previous[2000];static int valid;
static void put(u32 base,char c) {
    volatile u32* uart=(volatile u32*)(usize)base;
    while(uart[0x18/4]&(1U<<5))__asm__ volatile("":::"memory");
    uart[0]=(u8)c;
}
static void text(u32 base,const char* s){while(*s)put(base,*s++);}
static void number(u32 base,u32 n) {
    char digits[10];unsigned used=0;
    do{digits[used++]=(char)('0'+n%10);n/=10;}while(n);
    while(used)put(base,digits[--used]);
}
static void position(u32 base,u32 cell){text(base,"\033[");number(base,cell/80+1);put(base,';');number(base,cell%80+1);put(base,'H');}
u32 textdisp_api(void){return TEXTDISP_ABI;}
int textdisp_probe(const struct TextDisplayFrame* f){return f && f->uart && !f->framebuffer;}
void textdisp_present(const struct TextDisplayFrame* f) {
    static const u8 colors[8]={0,4,2,6,1,5,3,7};
    if(!textdisp_probe(f)||f->columns!=80||f->rows!=25)return;
    if(!valid) {
        volatile u32* uart=(volatile u32*)(usize)f->uart;
        uart[0x30/4]=0;uart[0x38/4]=0;uart[0x44/4]=0x7ff;
        uart[0x24/4]=13;uart[0x28/4]=1;uart[0x2c/4]=0x70;uart[0x30/4]=0x301;
    }
    if(f->force||!valid)text(f->uart,"\033[2J");
    u32 last=2000;u8 attribute=255;
    for(u32 i=0;i<2000;i++) {
        u16 cell=f->cells[i];
        if(!f->force&&valid&&cell==previous[i])continue;
        previous[i]=cell;
        if(last!=i)position(f->uart,i);
        u8 color=(u8)(cell>>8);
        if(color!=attribute) {
            text(f->uart,"\033[");number(f->uart,(color&8?90:30)+colors[color&7]);
            put(f->uart,';');number(f->uart,(color&128?100:40)+colors[(color>>4)&7]);put(f->uart,'m');attribute=color;
        }
        char c=(char)cell;put(f->uart,c>=32&&c<=126?c:' ');last=i+1;
    }
    position(f->uart,f->cursor);valid=1;
}
