/* A save-under cursor can move over the last complete browser frame while
   QuickJS renders into its separate Canvas surfaces. No JS/DOM reentry. */
static struct {
    struct GuiCanvas* canvas;
    u8* framebuffer;
    int valid,x,y,w,h,stride;
    u8 under[SDOS_MOUSE_CURSOR_WIDTH*SDOS_MOUSE_CURSOR_HEIGHT];
} browser_cursor;
static void browser_cursor_restore(struct GuiCanvas* c) {
    if(browser_cursor.valid&&browser_cursor.canvas==c&&browser_cursor.framebuffer==c->fb&&browser_cursor.stride==c->screen_w&&
       browser_cursor.y+browser_cursor.h<=c->screen_h&&browser_cursor.x+browser_cursor.w<=c->screen_w)
        for(int y=0;y<browser_cursor.h;y++)for(int x=0;x<browser_cursor.w;x++)
            c->fb[(browser_cursor.y+y)*c->screen_w+browser_cursor.x+x]=browser_cursor.under[y*SDOS_MOUSE_CURSOR_WIDTH+x];
    browser_cursor.valid=0;
}
static void browser_cursor_draw(struct GuiCanvas* c,int x,int y) {
    if(c->managed||!c->use_backbuffer||!c->fb){gui_draw_mouse(c,x,y);return;}
    x=gui_max_int(0,gui_min_int(c->screen_w-1,x));y=gui_max_int(0,gui_min_int(c->screen_h-1,y));
    browser_cursor.canvas=c;browser_cursor.framebuffer=c->fb;browser_cursor.stride=c->screen_w;
    browser_cursor.x=x;browser_cursor.y=y;
    browser_cursor.w=gui_min_int(SDOS_MOUSE_CURSOR_WIDTH,c->screen_w-x);
    browser_cursor.h=gui_min_int(SDOS_MOUSE_CURSOR_HEIGHT,c->screen_h-y);
    for(int row=0;row<browser_cursor.h;row++)for(int col=0;col<browser_cursor.w;col++)
        browser_cursor.under[row*SDOS_MOUSE_CURSOR_WIDTH+col]=c->fb[(y+row)*c->screen_w+x+col];
    browser_cursor.valid=1;
    struct GuiCanvas unclipped=*c;gui_clip_reset(&unclipped);gui_draw_mouse(&unclipped,x,y);
}
static void browser_cursor_present(struct GuiCanvas* c,int x,int y,int w,int h) {
    struct GuiCanvas partial=*c;
    partial.clip_enabled=1;partial.clip_x=x;partial.clip_y=y;partial.clip_w=w;partial.clip_h=h;
    gui_present(&partial);
}
static void browser_cursor_move(struct GuiCanvas* c,int x,int y) {
    int ox=browser_cursor.x,oy=browser_cursor.y,ow=browser_cursor.w,oh=browser_cursor.h;
    browser_cursor_restore(c);browser_cursor_draw(c,x,y);
    browser_cursor_present(c,ox,oy,ow,oh);
    browser_cursor_present(c,browser_cursor.x,browser_cursor.y,browser_cursor.w,browser_cursor.h);
}
