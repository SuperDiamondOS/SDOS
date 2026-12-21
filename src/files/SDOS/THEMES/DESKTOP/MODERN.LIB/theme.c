#include "theme_api.h"
/* "Modern": a Windows 10 style shell. Dark translucent taskbar (the
   compositor blends glass pixels, index 255, over the desktop at about 85%
   opacity), SDOS logo start button, search box, icon buttons with accent
   underlines, and a start menu with an app list and tiles. DESKTOP.BIN
   scales all of it with the display resolution (THEME_STYLE_MODERN).
   Palette indices: 17 navy background, 233/234 taskbar and menu greys,
   235/237 hover and active greys, 231 white text, 32 accent blue. */
int theme_info(struct DesktopTheme* out,usize size){
    if(!out||size<sizeof(*out))return -1;
    *out=(struct DesktopTheme){DESK_THEME_ABI,sizeof(*out),THEME_DESKTOP,"Modern",17,233,237,231,32,235,237,
        {0xD801,233,233,237,233,0,0,0,0},THEME_STYLE_FLAT|THEME_STYLE_MODERN};
    return 0;
}
void theme_panel(struct ThemeCanvas* c,int x,int y,int w,int h){
    if(!c||!c->pixels||c->stride<c->width||w<1||h<1)return;
    for(int yy=0;yy<h;yy++)for(int xx=0;xx<w;xx++){
        int px=x+xx,py=y+yy;if(px<0||py<0||px>=c->width||py>=c->height)continue;
        c->pixels[py*c->stride+px]=255;   /* glass */
    }
}
