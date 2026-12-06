#include "theme_api.h"
int theme_info(struct DesktopTheme* out,usize size){
    if(!out||size<sizeof(*out))return -1;
    *out=(struct DesktopTheme){DESK_THEME_ABI,sizeof(*out),THEME_WM,"Aero",17,24,81,231,32,25,117,{0x8001,74,25,117,66}};return 0;
}
void theme_panel(struct ThemeCanvas* c,int x,int y,int w,int h){
    if(!c||!c->pixels||c->stride<c->width||w<1||h<1)return;
    for(int yy=0;yy<h;yy++)for(int xx=0;xx<w;xx++){
        int px=x+xx,py=y+yy;if(px<0||py<0||px>=c->width||py>=c->height)continue;
        /* Palette-based glass highlight, no full-screen alpha/blur cost. */
        u8 color=yy==0?117:yy<h/2?25:24;
        if(xx==0||xx==w-1||yy==h-1)color=67;
        c->pixels[py*c->stride+px]=color;
    }
}
