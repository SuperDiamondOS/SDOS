#include "textdisp.h"
static void outb(u16 port,u8 value){__asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port));}
u32 textdisp_api(void){return TEXTDISP_ABI;}
int textdisp_probe(const struct TextDisplayFrame* f){return f && !f->framebuffer && !f->uart;}
void textdisp_present(const struct TextDisplayFrame* f) {
    if(!textdisp_probe(f)||!f->cells||f->columns!=80||f->rows!=25)return;
    volatile u16* vga=(volatile u16*)(usize)0xb8000;
    /* Without a boot framebuffer the cells are this memory. Copying it onto itself for every piece of
       text is slow, above all in a virtual machine, where each access leaves the guest. */
    if(f->cells!=vga)for(u32 i=0;i<2000;i++)vga[i]=f->cells[i];
    outb(0x3d4,0x0f);outb(0x3d5,(u8)f->cursor);
    outb(0x3d4,0x0e);outb(0x3d5,(u8)(f->cursor>>8));
}
