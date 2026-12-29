#include "theme_api.h"
#include "browser_image.h"
static struct DesktopTheme appearance;
static theme_panel_fn panel_code;
static int theme_handle;
static struct BrowserBitmap wallpaper;
static const char* asset_notice="";
static int assets_loaded;
static char loaded_desktop_theme[128],loaded_wm_theme[128],loaded_wallpaper[256];
static int load_theme(const struct KernelApi* a,const char* path,u32 kind,struct DesktopTheme* t){
    if(!path[0])return 0;
    int h=a->lib_open(path);if(h<=0)return 0;
    theme_info_fn info=(theme_info_fn)a->lib_get_export(h,"theme_info");
    struct DesktopTheme candidate={0};
    if(!info||info(&candidate,sizeof(candidate))||candidate.abi!=DESK_THEME_ABI||candidate.size!=sizeof(candidate)||candidate.kind!=kind){a->lib_close(h);return 0;}
    *t=candidate;return h;
}
static void assets_load(const struct KernelApi* a,const struct DesktopConfig* cfg,int force){
    /* Clock, tray and dock changes do not invalidate decoded assets. Failed
       probes are cached too; explicit refresh retries same-path replacements. */
    if(!force&&assets_loaded&&desk_equal(loaded_desktop_theme,cfg->desktop_theme)&&
       desk_equal(loaded_wm_theme,cfg->wm_theme)&&desk_equal(loaded_wallpaper,cfg->wallpaper))return;
    assets_loaded=1;
    desk_copy(loaded_desktop_theme,cfg->desktop_theme,sizeof(loaded_desktop_theme));
    desk_copy(loaded_wm_theme,cfg->wm_theme,sizeof(loaded_wm_theme));
    desk_copy(loaded_wallpaper,cfg->wallpaper,sizeof(loaded_wallpaper));
    panel_code=0;if(theme_handle)a->lib_close(theme_handle);theme_handle=0;
    appearance=theme_default();asset_notice="";
    theme_handle=load_theme(a,cfg->desktop_theme,THEME_DESKTOP,&appearance);
    if(theme_handle)panel_code=(theme_panel_fn)a->lib_get_export(theme_handle,"theme_panel");
    else if(cfg->desktop_theme[0])asset_notice="Desktop theme unavailable; using built-in.";
    struct DesktopTheme wm=theme_default();int h=load_theme(a,cfg->wm_theme,THEME_WM,&wm);
    if(!h&&cfg->wm_theme[0])asset_notice="WM theme unavailable; using built-in.";
    a->desktop_control(DESK_THEME,&wm.chrome,sizeof(wm.chrome));if(h)a->lib_close(h);
    if(wallpaper.pixels)a->mem_free(wallpaper.pixels);
    if(wallpaper.alpha)a->mem_free(wallpaper.alpha);
    wallpaper=(struct BrowserBitmap){0};
    if(!cfg->wallpaper[0]||cfg->wallpaper[0]=='@')return;
    usize size=0,n=0;
    if(a->fs_get_file_size(cfg->wallpaper,&size)||size<8||size>32U*1024*1024){asset_notice="Wallpaper missing/too large; using background.";return;}
    u8* data=a->mem_alloc(size);if(!data){asset_notice="Not enough memory for wallpaper.";return;}
    if(a->fs_read_file(cfg->wallpaper,data,size,&n)||n!=size){a->mem_free(data);asset_notice="Wallpaper read failed.";return;}
    const char* lib=data[0]==137?"/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB":data[0]==255?"/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB":0;
    int rc=-1;h=lib?a->lib_open(lib):0;
    if(h>0){
        int (*decode)(const struct KernelApi*,const u8*,usize,u32,u32,struct BrowserBitmap*)=
            (void*)a->lib_get_export(h,"image_decode_scaled");
        if(decode)rc=decode(a,data,n,2048,2048,&wallpaper);
        else{int (*basic)(const struct KernelApi*,const u8*,usize,struct BrowserBitmap*)=(void*)a->lib_get_export(h,"image_decode");if(basic)rc=basic(a,data,n,&wallpaper);}
        a->lib_close(h);
    }
    a->mem_free(data);
    if(rc||!wallpaper.pixels||!wallpaper.width||!wallpaper.height){
        if(wallpaper.pixels)a->mem_free(wallpaper.pixels);
        if(wallpaper.alpha)a->mem_free(wallpaper.alpha);
        wallpaper=(struct BrowserBitmap){0};asset_notice="Wallpaper decoder unavailable (use PNG/JPEG).";
    }
}
static void paint_panel(struct GuiCanvas* c,int x,int y,int w,int h){
    if(panel_code){struct ThemeCanvas t={c->fb,c->screen_w,c->screen_h,c->screen_w};panel_code(&t,x,y,w,h);}
    else{gui_fill_rect(c,x,y,w,h,appearance.panel);gui_fill_rect(c,x,y,w,1,appearance.panel_light);}
}
static void paint_wallpaper(struct GuiCanvas* c,const struct DesktopConfig* cfg,const struct MonitorInfo* m){
    if(!wallpaper.pixels){
        if(cfg->wallpaper[0]=='@')for(int y=0;y<m->height;y++){
            int curve=(y*y/(m->height?m->height:1))/3;
            gui_fill_rect(c,m->x,m->y+y,m->width,1,y<m->height/2?17:18);
            gui_fill_rect(c,m->x+curve,m->y+y,m->width/3,1,24+(y*3/m->height));}
        return;
    }
    int sw=wallpaper.width,sh=wallpaper.height,dw=m->width,dh=m->height;
    if(cfg->wallpaper_mode!=2){
        int by_width=(long long)sw*dh>(long long)sh*dw;
        if(cfg->wallpaper_mode==1)by_width=!by_width;
        if(by_width)dh=sh*dw/sw;else dw=sw*dh/sh;
    }
    if(dw<1)dw=1;
    if(dh<1)dh=1;
    int ox=(m->width-dw)/2,oy=(m->height-dh)/2,smooth=c->text_aa&&!wallpaper.alpha&&(dw!=sw||dh!=sh);
    if(smooth)mix_prepare();
    for(int y=0;y<m->height;y++)for(int x=0;x<m->width;x++){
        int xx=x-ox,yy=y-oy;if(xx<0||yy<0||xx>=dw||yy>=dh)continue;
        usize p=(usize)(yy*sh/dh)*sw+xx*sw/dw;
        if(smooth){       /* this and half a pixel further, both ways */
            usize row=(usize)((2*yy+1)*sh/(2*dh))*sw,column=(usize)((2*xx+1)*sw/(2*dw));const u8* q=wallpaper.pixels;
            gui_put_pixel_abs(c,m->x+x,m->y+y,mix_table[mix_table[q[p]][q[p-xx*sw/dw+column]]][mix_table[q[row+xx*sw/dw]][q[row+column]]]);continue;}
        if(!wallpaper.alpha||wallpaper.alpha[p]>=128)gui_put_pixel_abs(c,m->x+x,m->y+y,wallpaper.pixels[p]);
    }
}
