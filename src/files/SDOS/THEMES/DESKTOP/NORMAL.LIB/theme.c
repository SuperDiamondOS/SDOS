#include "theme_api.h"
/* "Normal": a flat dark taskbar like common desktop systems. Plain start
   button, running apps shown flat with the focused one highlighted and
   underlined in the accent color, dark start menu and popups. Palette
   indices: 234 near-black panel, 237/238 hover greys, 231 white text,
   32 accent blue, 24 blue desktop background. */
int theme_info(struct DesktopTheme* out,usize size){
    if(!out||size<sizeof(*out))return -1;
    *out=(struct DesktopTheme){DESK_THEME_ABI,sizeof(*out),THEME_DESKTOP,"Normal",24,234,237,231,32,238,236,
        {0,0,0,0,0,0,0,0,0},THEME_STYLE_FLAT};
    return 0;
}
void theme_panel(struct ThemeCanvas* c,int x,int y,int w,int h){
    if(!c||!c->pixels||c->stride<c->width||w<1||h<1)return;
    for(int yy=0;yy<h;yy++)for(int xx=0;xx<w;xx++){
        int px=x+xx,py=y+yy;if(px<0||py<0||px>=c->width||py>=c->height)continue;
        c->pixels[py*c->stride+px]=234;
    }
}
