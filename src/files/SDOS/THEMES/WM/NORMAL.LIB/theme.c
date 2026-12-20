#include "theme_api.h"
/* "Normal": light, flat window chrome like common desktop systems. White
   title bars with black title text (grey when the window is not focused),
   the app's red close box folded into the bar, and a thin accent border on
   all four sides (grey when not focused). Palette indices: 231 white,
   16 black, 246 grey text, 32 accent blue, 248 grey border. */
int theme_info(struct DesktopTheme* out,usize size){
    if(!out||size<sizeof(*out))return -1;
    *out=(struct DesktopTheme){DESK_THEME_ABI,sizeof(*out),THEME_WM,"Normal",25,231,255,16,32,255,32,
        {1U|DESK_CHROME_TEXT|DESK_CHROME_FRAME,231,231,32,231,16,246,248,0},0};
    return 0;
}
void theme_panel(struct ThemeCanvas* c,int x,int y,int w,int h){
    if(!c||!c->pixels||c->stride<c->width||w<1||h<1)return;
    for(int yy=0;yy<h;yy++)for(int xx=0;xx<w;xx++){
        int px=x+xx,py=y+yy;if(px<0||py<0||px>=c->width||py>=c->height)continue;
        c->pixels[py*c->stride+px]=231;
    }
}
