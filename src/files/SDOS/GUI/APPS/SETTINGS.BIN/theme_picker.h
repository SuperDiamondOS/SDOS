#include "theme_api.h"
#include "desktop_color.h"
struct ThemeChoice {char path[128];struct DesktopTheme theme;};
static void theme_preview(struct GuiCanvas* c,const struct DesktopTheme* t,int x,int y,int w,int h,u32 kind){
    for(int yy=0;yy<h;yy++)gui_fill_rect(c,x,y+yy,w,1,yy<h/2?24:30);
    int wx=x+w/8,wy=y+h/6,ww=w*3/4,wh=h*2/3,th=h<90?7:22;
    gui_fill_rect(c,wx,wy,ww,wh,250);
    gui_fill_rect(c,wx+1,wy+th,ww-2,wh-th-1,253);
    int px=kind==THEME_WM?wx:x,py=kind==THEME_WM?wy:y+h-th;
    int pw=kind==THEME_WM?ww:w;
    for(int yy=0;yy<th;yy++)for(int xx=0;xx<pw;xx++){
        u8 bg=c->fb[(py+yy)*c->screen_w+px+xx],ink=t->panel;
        if(t->chrome.enabled&1){ink=yy<th/2?t->chrome.top:t->chrome.bottom;
            unsigned alpha=(t->chrome.enabled>>8)&255;if(alpha)ink=desk_blend(ink,bg,alpha);}
        gui_put_pixel_abs(c,px+xx,py+yy,ink);
    }
    int light=kind==THEME_WM&&(t->chrome.enabled&DESK_CHROME_TEXT);
    gui_fill_rect(c,px,py,pw,1,t->border);
    if(kind==THEME_WM&&(t->chrome.enabled&DESK_CHROME_FRAME)){gui_fill_rect(c,wx,wy,1,wh,t->chrome.border);
        gui_fill_rect(c,wx+ww-1,wy,1,wh,t->chrome.border);gui_fill_rect(c,wx,wy+wh-1,ww,1,t->chrome.border);}
    if(!light)gui_fill_rect(c,px+pw-th+2,py+2,th-4,th-4,124);
    if(h>=90){gui_draw_text(c,wx+8,wy+32,16,"Example window");
        gui_fill_rect(c,wx+8,wy+52,ww-16,24,245);gui_draw_text(c,wx+16,wy+60,16,"Preview only");
        u8 ink=light?t->chrome.text:t->text;
        gui_draw_text(c,px+5,py+7,ink,kind==THEME_WM?"Title bar":"Start     Application");
        if(light)gui_draw_text(c,px+pw-12,py+7,ink,"x");}
}
static int choose_theme(const struct KernelApi* a,struct GuiCanvas* c,const char* dir,u32 kind,char path[128]){
    int count=1,capacity=8,selection=0,scroll=0,dirty=1,previous=MOUSE_BTN_LEFT,confirmed=0;
    struct ThemeChoice* choices=a->mem_alloc(capacity*sizeof(*choices));if(!choices)return 0;
    choices[0]=(struct ThemeChoice){.theme=theme_default()};desk_copy(choices[0].theme.name,"None",32);
    struct FsDirEntry e;
    for(usize i=0;a->fs_list_dir(dir,i,&e);i++){
        if(e.is_directory)continue;
        usize n=0;while(e.name[n])n++;
        if(n<4||e.name[n-4]!='.'||(e.name[n-3]|32)!='l'||(e.name[n-2]|32)!='i'||(e.name[n-1]|32)!='b')continue;
        struct ThemeChoice item={0};desk_copy(item.path,dir,128);usize k=0;while(item.path[k])k++;
        if(k+n+2>128)continue;
        item.path[k++]='/';desk_copy(item.path+k,e.name,128-k);
        int handle=a->lib_open(item.path);if(handle<=0)continue;
        theme_info_fn info=(theme_info_fn)a->lib_get_export(handle,"theme_info");
        int valid=info&&!info(&item.theme,sizeof(item.theme))&&item.theme.abi==DESK_THEME_ABI&&item.theme.size==sizeof(item.theme)&&item.theme.kind==kind;
        a->lib_close(handle);if(!valid)continue;item.theme.name[31]=0;
        if(count==capacity){int next=capacity*2;struct ThemeChoice* grown=a->mem_alloc(next*sizeof(*choices));if(!grown)break;
            for(int j=0;j<count;j++)grown[j]=choices[j];
            a->mem_free(choices);choices=grown;capacity=next;}
        if(desk_equal(item.path,path))selection=count;
        choices[count++]=item;
    }
    scroll=selection/4*4;
    while(a->desktop_start(DESKTOP_EXIT_PENDING)<=0){
        if(dirty){gui_clear(c,232);gui_draw_window(c,0,0,c->view_w,c->view_h,kind==THEME_WM?"Window manager themes":"Desktop themes");
            button(c,c->view_w-18,2,16,"X",124);
            for(int i=0;i<4&&scroll+i<count;i++){int n=scroll+i,y=38+i*64;
                gui_fill_rect(c,10,y,184,58,n==selection?34:236);theme_preview(c,&choices[n].theme,14,y+4,60,48,kind);
                char label[15];desk_copy(label,choices[n].theme.name,15);gui_draw_text(c,80,y+25,231,label);}
            theme_preview(c,&choices[selection].theme,206,38,292,222,kind);
            gui_draw_text(c,206,276,231,choices[selection].theme.name);
            gui_draw_text(c,206,294,245,"Confirm applies this theme.");
            button(c,10,306,86,"Previous",24);button(c,104,306,90,"Next",24);
            button(c,206,c->view_h-36,140,"Confirm",34);button(c,354,c->view_h-36,144,"Cancel",24);
            gui_present(c);dirty=0;
        }
        char key=a->read_char_nonblock();if(key==27)break;
        struct GuiMouseInput m;
        if(!gui_mouse_sample(c,a,previous,&m)){
            if(m.left_pressed){int x=m.view_x,y=m.view_y;
                if(hit(x,y,c->view_w-18,2,16)||hit(x,y,354,c->view_h-36,144))break;
                if(hit(x,y,206,c->view_h-36,140)){desk_copy(path,choices[selection].path,128);confirmed=1;break;}
                for(int i=0;i<4&&scroll+i<count;i++)if(gui_in_rect(x,y,10,38+i*64,184,58)){selection=scroll+i;dirty=1;}
                if(hit(x,y,10,306,86)&&scroll>=4){scroll-=4;dirty=1;}
                if(hit(x,y,104,306,90)&&scroll+4<count){scroll+=4;dirty=1;}
            }previous=m.buttons;
        }gui_idle(a);
    }
    a->mem_free(choices);return confirmed;
}
