#include "driver_pci.h"
/* Standard VGA mode 12h, 640x480 at 60 Hz. The 256-color software surface
   is quantized to the 16 physical VGA planes without changing GUI APIs. */
static const u8 seq[5]={3,1,15,0,6};
static const u8 crtc[25]={0x5f,0x4f,0x50,0x82,0x54,0x80,0x0b,0x3e,0,0x40,
    0,0,0,0,0,0,0xea,0x8c,0xdf,0x28,0,0xe7,4,0xe3,0xff};
static const u8 gc[9]={0,0,0,0,0,0,5,15,255};
static const u8 colors[16][3]={
    {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},
    {128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255}};
static u8 shades[256];
static void indexed(u16 port,u8 index,u8 value) { drv_out8(port,index);drv_out8((u16)(port+1),value); }
int vga640_api(void) { return 1; }
int vga640_backend(void) { return 2; }
int vga640_probe(void) {
    struct DriverPci d={0};
    for(u32 b=0;b<256;b++) for(u32 s=0;s<32;s++) {
        d.bus=(u8)b;d.slot=(u8)s;
        u32 id=drv_pci_read(&d,0);
        if(id!=0x04168086U && id!=0x11111234U) continue;
        if((drv_pci_read(&d,8)>>16)==0x0300) return 1;
    }
    return 0;
}
void vga640_palette(u8 index,u8 r,u8 g,u8 b) {
    u32 best=0xffffffffU;
    u8 chosen=0;
    /* No spatial dithering: a solid source color stays solid everywhere. */
    for(u8 i=0;i<16;i++) {
        int dr=(int)r-colors[i][0],dg=(int)g-colors[i][1],db=(int)b-colors[i][2];
        u32 cost=(u32)(dr*dr+dg*dg+db*db);
        if(cost<best) {best=cost;chosen=i;}
    }
    shades[index]=chosen;
}
int vga640_mode(int width,int height) {
    if(width!=640 || height!=480) return -1;
    /* Blank through the sequencer only while programming timing registers. */
    indexed(0x3c4,1,0x21); drv_out8(0x3c2,0xe3);
    for(u8 i=0;i<5;i++) indexed(0x3c4,i,(u8)(seq[i]|(i==1?0x20:0)));
    indexed(0x3d4,0x11,0x0c);
    for(u8 i=0;i<25;i++) indexed(0x3d4,i,crtc[i]);
    for(u8 i=0;i<9;i++) indexed(0x3ce,i,gc[i]);
    for(u8 i=0;i<21;i++) {
        u8 v=i<16?i:i==16?1:i==18?15:0;
        (void)drv_in8(0x3da);drv_out8(0x3c0,i);drv_out8(0x3c0,v);
    }
    drv_out8(0x3c6,255);
    for(u8 i=0;i<16;i++) {
        drv_out8(0x3c8,i);
        for(u8 c=0;c<3;c++) drv_out8(0x3c9,(u8)(colors[i][c]>>2));
        shades[i]=i;
    }
    static const u8 steps[6]={0,95,135,175,215,255};
    for(u32 i=16;i<232;i++) {u32 n=i-16;vga640_palette((u8)i,steps[n/36],steps[(n/6)%6],steps[n%6]);}
    for(u32 i=232;i<256;i++) {u8 v=(u8)(8+(i-232)*10);vga640_palette((u8)i,v,v,v);}
    volatile u8* vram=(volatile u8*)(usize)0xa0000;
    for(u32 i=0;i<38400;i++) vram[i]=0;
    (void)drv_in8(0x3da);drv_out8(0x3c0,0x20);indexed(0x3c4,1,1);
    return 0;
}
void vga640_present(const u8* src,int stride,int x,int y,int w,int h) {
    if(!src || stride<640 || w<=0 || h<=0 || x>=640 || y>=480) return;
    int right=x+w,bottom=y+h;
    if(x<0) x=0;
    if(y<0) y=0;
    if(right>640) right=640;
    if(bottom>480) bottom=480;
    if(x>=right || y>=bottom)return;
    int first=x/8,last=(right+7)/8;
    volatile u8* vram=(volatile u8*)(usize)0xa0000;
    for(u8 plane=0;plane<4;plane++) {
        indexed(0x3c4,2,(u8)(1U<<plane));
        for(int row=y;row<bottom;row++) for(int col=first;col<last;col++) {
            u8 bits=0;const u8* pixels=src+(usize)row*(usize)stride+(usize)col*8;
            for(u8 p=0;p<8;p++) bits|=(u8)(((shades[pixels[p]]>>plane)&1U)<<(7-p));
            vram[row*80+col]=bits;
        }
    }
    indexed(0x3c4,2,15);
}
