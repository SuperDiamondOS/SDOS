/* 16x16 built-in tray glyphs. 255 is transparent, so the panel (built-in
   or theme/glass) shows through; strokes are 1px, symmetric about x=7.5. */
static void ipixel(struct TrayItem* t,int x,int y,u8 color){if(x>=0&&x<16&&y>=0&&y<16)t->pixels[y*16+x]=color;}
static void irect(struct TrayItem* t,int x,int y,int w,int h,u8 color){for(int yy=y;yy<y+h;yy++)for(int xx=x;xx<x+w;xx++)ipixel(t,xx,yy,color);}
static void imask(struct TrayItem* t,const char* const* rows,int x,int y,u8 color){
    for(int r=0;rows[r];r++)for(int c=0;rows[r][c];c++)if(rows[r][c]=='#')ipixel(t,x+c,y+r,color);}
/* Digit = signal bar owning the pixel (1 dot .. 4 outer arc). */
static const char* const wifi_rows[]={
    "................","................","....44444444....","..44........44..",
    ".4............4.","4....333333....4","...33......33...","..3..........3..",
    "......2222......",".....2....2.....","....2......2....","................",
    ".......11.......",".......11.......",0};
/* bars 1..4 lit, 0 = associated but no signal reading, <0 = disconnected. */
static void wifi_icon(struct TrayItem* t,int bars){
    for(int y=0;wifi_rows[y];y++)for(int x=0;x<16;x++){int b=wifi_rows[y][x]-'0';
        if(b>=1&&b<=4)ipixel(t,x,y,b<=bars?231:242);}
    if(bars<0)for(int i=0;i<4;i++){ipixel(t,12+i,12+i,196);ipixel(t,15-i,12+i,196);}
}
static const char* const bolt_rows[]={"...##","..##.",".##..","#####","..##.",".##..","##...",0};
static const char* const plug_rows[]={".#.#.",".#.#.","#####","#####",".###.","..#..",0};
/* ac: plug (and cord) under the battery; charging adds a bolt badge. */
static void battery_icon(struct TrayItem* t,u32 percent,int ac,int charging){
    int y=ac?0:4;
    irect(t,1,y,13,8,231);irect(t,2,y+1,11,6,255);irect(t,14,y+2,2,4,231);
    if(percent<=100){int w=((int)percent*9+50)/100;if(percent&&!w)w=1;
        irect(t,3,y+2,w,4,ac?77:percent<=20?196:231);}
    if(ac){imask(t,plug_rows,5,9,231);for(int x=0;x<7;x++)ipixel(t,x,15,231);}
    if(charging)imask(t,bolt_rows,11,9,220);
}
