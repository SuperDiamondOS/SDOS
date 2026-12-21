#include "theme_api.h"
/* "Modern": Windows 10 style window chrome. White title bars with black
   title text (grey when the window is not focused), a 1-pixel accent border
   on all four sides (light grey when not focused), and a close box that
   turns red with a white cross while the pointer is over it.
   Palette indices: 231 white, 16 black, 246 grey text, 32 accent blue,
   250 light grey border. */
int theme_info(struct DesktopTheme* out,usize size){
    if(!out||size<sizeof(*out))return -1;
    *out=(struct DesktopTheme){DESK_THEME_ABI,sizeof(*out),THEME_WM,"Modern",17,231,254,16,32,250,32,
        {1U|DESK_CHROME_TEXT|DESK_CHROME_FRAME|DESK_CHROME_HOVER,231,231,32,231,16,246,250,0},0};
    return 0;
}
void theme_panel(struct ThemeCanvas* c,int x,int y,int w,int h){
    if(!c||!c->pixels||c->stride<c->width||w<1||h<1)return;
    for(int yy=0;yy<h;yy++)for(int xx=0;xx<w;xx++){
        int px=x+xx,py=y+yy;if(px<0||py<0||px>=c->width||py>=c->height)continue;
        c->pixels[py*c->stride+px]=231;
    }
}
