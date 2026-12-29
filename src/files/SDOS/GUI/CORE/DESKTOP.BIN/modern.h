/* Windows 10 style shell (THEME_STYLE_MODERN), included by main.c.
   Everything is sized in "units" of the bar's monitor: 1 below 1300 pixels
   of height, 2 up to 2000, 3 above (4K). Horizontal bars only; vertical
   bars keep the classic flat layout. */
static int modern(void){return (appearance.style&THEME_STYLE_MODERN)!=0;}
static int ui_scale(const struct MonitorInfo* m){return m->height>=2000?3:m->height>=1300?2:1;}
static char search_text[32];
static int search_len;

/* 16x16 one-bit art, bit 15 = leftmost pixel. */
static const u16 glyph_search[16]={
    0x0000,0x07C0,0x0820,0x1010,0x2008,0x2008,0x2008,0x2008,
    0x1010,0x0830,0x07F8,0x001C,0x000E,0x0007,0x0002,0x0000};
static const u16 glyph_menu[16]={
    0,0,0,0x7FFE,0x7FFE,0,0,0x7FFE,0x7FFE,0,0,0x7FFE,0x7FFE,0,0,0};
static const u16 glyph_folder[16]={
    0,0,0x7C00,0x4200,0x7FFE,0x4002,0x4002,0x4002,0x4002,0x4002,0x4002,0x4002,0x7FFE,0,0,0};
static const u16 glyph_gear[16]={
    0,0x0180,0x1998,0x1FF8,0x0E70,0x0C30,0x7818,0x781E,0x781E,0x1818,0x0C30,0x0E70,0x1FF8,0x1998,0x0180,0};
static const u16 glyph_power[16]={
    0,0x0180,0x0180,0x0D90,0x1998,0x318C,0x2184,0x6006,0x6006,0x6006,0x300C,0x1818,0x0FF0,0x03C0,0,0};
static const u16 glyph_exit[16]={      /* a door with an arrow out of it */
    0,0x7F00,0x4100,0x4100,0x4110,0x4018,0x400C,0x47FE,0x47FE,0x400C,0x4018,0x4110,0x4100,0x4100,0x7F00,0};
static const u16 glyph_terminal[16]={
    0,0x7FFE,0x4002,0x5002,0x4802,0x4402,0x4802,0x5002,0x4002,0x41F2,0x4002,0x4002,0x7FFE,0,0,0};
static void art(struct GuiCanvas* c,const u16 bits[16],int x,int y,int s,u8 color){
    if(c->text_aa){
        u8 mask[256];for(int i=0;i<256;i++)mask[i]=(bits[i/16]>>(15-i%16))&1;
        gui_draw_mask(c,mask,16,x,y,16*s,color);return;
    }
    for(int yy=0;yy<16;yy++)for(int xx=0;xx<16;xx++)if(bits[yy]&(0x8000>>xx))
        gui_fill_rect_abs(c,x+xx*s,y+yy*s,s,s,color);
}
static void text_s(struct GuiCanvas* c,int x,int y,u8 color,const char* t,int s){gui_draw_text_scaled(c,x,y,color,t,s);}
static int text_len(const char* t){int n=0;while(t[n])n++;return n;}
/* A rounded app square with its initial, size px wide. */
static void app_badge(struct GuiCanvas* c,int x,int y,int size,u8 color,char initial,int s){
    round_rect(c,x,y,size,size,gui_max_int(size/8,1),color);
    char t[2]={initial,0};int ts=size>=24*s?s+(size>=48*s?1:0):s;
    text_s(c,x+(size-8*ts)/2,y+(size-8*ts)/2,231,t,ts);
}
static void tray_icon_scaled(struct GuiCanvas* c,const struct TrayItem* item,int x,int y,int s){
    for(int yy=0;yy<16;yy++)for(int xx=0;xx<16;xx++)if(item->pixels[yy*16+xx]!=255)
        gui_fill_rect_abs(c,x+xx*s,y+yy*s,s,s,item->pixels[yy*16+xx]);
}
static char lower(char ch){return ch>='A'&&ch<='Z'?ch+32:ch;}
static int matches(const char* label){
    if(!search_len)return 1;
    for(int i=0;label[i];i++){int j=0;while(j<search_len&&label[i+j]&&lower(label[i+j])==lower(search_text[j]))j++;if(j==search_len)return 1;}
    return 0;
}
/* Start menu app list: alphabetical (indices into icons[]). */
static int sorted_apps(int out[]){
    int n=0;for(int i=0;i<ICON_COUNT;i++)out[n++]=i;
    for(int i=1;i<n;i++){int v=out[i],j=i;
        while(j){const char*p=icons[out[j-1]].label,*q=icons[v].label;while(*p&&lower(*p)==lower(*q)){p++;q++;}
            if(lower(*p)<=lower(*q))break;out[j]=out[j-1];j--;}
        out[j]=v;}
    return n;
}
static int first_match(void){int order[ICON_COUNT];int n=sorted_apps(order);for(int i=0;i<n;i++)if(matches(icons[order[i]].label))return order[i];return -1;}

static int modern_bar_thickness(const struct MonitorInfo* m){return 40*ui_scale(m);}

static void paint_bar_modern(struct GuiCanvas* c,int index,int focus){
    struct Bar* b=&bars[index];struct DeskRect r=b->rect;int s=ui_scale(&b->monitor),H=r.h;
    paint_panel(c,r.x,r.y,r.w,r.h);region(r.x,r.y,r.w,r.h);
    add_hit(r.x,r.y,r.w,r.h,H_BAR,0,index);
    for(int i=0;i<DESK_TRAY_MAX;i++)tray_shown[index][i]=0;
    /* Start button: the star, brighter while hovered or open. */
    int open=popup==-1&&popup_bar==index,hot=hovered(r.x,r.y,48*s,H);
    if(open)gui_fill_rect_abs(c,r.x,r.y,48*s,H,appearance.panel_light);
    else if(hot)gui_fill_rect_abs(c,r.x,r.y,48*s,H,appearance.button);
    start_icon(c,r.x+12*s,r.y+(H-24*s)/2,24*s,hot||open);
    add_hit(r.x,r.y,48*s,H,H_START,0,index);
    /* Search box. */
    int sw=gui_min_int(240*s,r.w/5),sx=r.x+48*s,sy=r.y+4*s,sh=H-8*s;
    int searching=open&&search_len;
    gui_fill_rect_abs(c,sx,sy,sw,sh,searching||hovered(sx,sy,sw,sh)?231:254);
    art(c,glyph_search,sx+8*s,sy+(sh-16*s)/2,s,240);
    if(open&&search_len){
        char shown[32];desk_copy(shown,search_text,sizeof(shown));
        int room=(sw-36*s)/(8*s);if(room<0)room=0;if(room<31)shown[room]=0;
        text_s(c,sx+32*s,sy+(sh-8*s)/2,16,shown,s);
        int cx=sx+32*s+text_len(shown)*8*s;gui_fill_rect_abs(c,cx,sy+(sh-12*s)/2,s,12*s,16);
    }else text_s(c,sx+32*s,sy+(sh-8*s)/2,243,sw>=200*s?"Type here to search":"Search",s);
    add_hit(sx,sy,sw,sh,H_SEARCH,0,index);
    /* Right side: clock (two lines), tray icons, overflow chevron. */
    struct RtcDateTime t={0};char clock[16]="--:--",date[16]="";
    if(c->api->rtc_get_time&&!c->api->rtc_get_time(&t))desk_clock(&t,&config,clock,date);
    int clockw=gui_max_int(text_len(clock),text_len(date))*8*s+16*s;
    int cx=r.x+r.w-clockw-6*s;
    if(hovered(cx,r.y,clockw,H))gui_fill_rect_abs(c,cx,r.y,clockw,H,appearance.button);
    if(date[0]){text_s(c,cx+(clockw-text_len(clock)*8*s)/2,r.y+H/2-10*s,231,clock,s);
        text_s(c,cx+(clockw-text_len(date)*8*s)/2,r.y+H/2+2*s,231,date,s);}
    else text_s(c,cx+(clockw-text_len(clock)*8*s)/2,r.y+(H-8*s)/2,231,clock,s);
    add_hit(cx,r.y,clockw,H,H_CLOCK,0,index);
    gui_fill_rect_abs(c,r.x+r.w-5*s,r.y,s,H,236);   /* "show desktop" edge line */
    int step=24*s+4*s,visible=0;
    for(int i=0;i<item_count;i++){int p=desk_tray_index(&config,items[i].key);if(p<0||!config.trays[p].hidden)visible++;}
    int apps_from=sx+sw+4*s;
    int max_tray=(cx-apps_from-200*s)/step;if(max_tray<0)max_tray=0;if(max_tray>8)max_tray=8;
    int count=visible>max_tray?max_tray:visible;
    int tx=cx-(count+1)*step;
    if(hovered(tx,r.y,step,H))gui_fill_rect_abs(c,tx,r.y,step,H,appearance.button);
    text_s(c,tx+(step-8*s)/2,r.y+(H-8*s)/2,231,"^",s);add_hit(tx,r.y,step,H,H_OVERFLOW,0,index);
    int shown=0;
    for(int i=0;i<item_count&&shown<count;i++){int p=desk_tray_index(&config,items[i].key);if(p>=0&&config.trays[p].hidden)continue;
        int x=tx+step*(shown+1);
        if(hovered(x,r.y,step,H))gui_fill_rect_abs(c,x,r.y,step,H,appearance.button);
        tray_icon_scaled(c,&items[i],x+(step-16*s)/2,r.y+(H-16*s)/2,s);
        add_hit(x,r.y,step,H,H_TRAY,i,index);tray_shown[index][i]=1;shown++;}
    /* Running apps. */
    int start=apps_from,finish=tx-4*s;
    if(unlocked){text_s(c,start,r.y+(H-8*s)/2,245,":",s);add_hit(start,r.y,8*s,H,H_GRIP,0,index);start+=12*s;}
    int bw=config.app_style==0?48*s:config.app_style==1?150*s:170*s;
    int room=(finish-start-20*s)/bw;if(room<0)room=0;
    int local=desk_monitor(&config,b->monitor.key)->local_apps,total=0;
    for(int i=0;i<app_count;i++)if(!local||desk_window_on(&app_windows[i],&b->monitor))total++;
    if(room<=0||b->page<0||!total||b->page>(total-1)/room)b->page=0;
    int skip=b->page*room,matched=0,shown_apps=0;
    for(int i=0;i<app_count&&shown_apps<room;i++){
        const struct DeskWindow* app=&app_windows[i];
        if(local&&!desk_window_on(app,&b->monitor))continue;
        if(matched++<skip)continue;
        int x=start+(shown_apps++)*bw,task=app->task;char label[24];u8 color;const u32* icon=task_label(c->api,app,label,&color);
        if(task==focus)gui_fill_rect_abs(c,x,r.y,bw,H,appearance.panel_light);
        else if(hovered(x,r.y,bw,H))gui_fill_rect_abs(c,x,r.y,bw,H,appearance.button);
        if(task==focus)gui_fill_rect_abs(c,x,r.y+H-2*s,bw,2*s,appearance.accent);
        else gui_fill_rect_abs(c,x+4*s,r.y+H-2*s,bw-8*s,2*s,appearance.accent);
        int textx=x+8*s;
        if(config.app_style!=1){int is=24*s,ix=config.app_style==0?x+(bw-is)/2:x+12*s,iy=r.y+(H-is)/2;
            if(icon)app_icon(c,icon,ix,iy,is);else app_badge(c,ix,iy,is,color,label[0],s);textx=x+44*s;}
        if(config.app_style!=0){int max=(x+bw-textx-4*s)/(8*s);if(max<0)max=0;if(max<23)label[max]=0;text_s(c,textx,r.y+(H-8*s)/2,231,label,s);}
        add_hit(x,r.y,bw,H,H_APP,task,index);
    }
    if(room&&total>room){int x=start+room*bw;text_s(c,x+4*s,r.y+(H-8*s)/2,231,">",s);add_hit(x,r.y,16*s,H,H_PAGE,0,index);}
}

struct MenuItem;static void menu_row(struct GuiCanvas* c,int x,int y,int w,int h,int s,const struct MenuItem* item);
static void paint_power_menu(struct GuiCanvas* c,int x,int bottom,int s);static int power_open;
static const int rail_actions[2];
static int start_menu_w(int s){return (48+236+2*104+20)*s;}
static int start_menu_h(int s){return 600*s;}   /* 11 apps + 8 letter headers */
static void paint_start_apps(struct GuiCanvas* c,struct DeskRect p,int s){
    gui_fill_rect_abs(c,p.x,p.y,p.w,p.h,234);
    /* Left rail: menu glyph on top; files, settings and power at the bottom. */
    int rail=48*s;gui_fill_rect_abs(c,p.x,p.y,rail,p.h,233);
    art(c,glyph_menu,p.x+16*s,p.y+14*s,s,231);
    /* App list: alphabetical with letter headers, or search results. */
    int lx=p.x+rail+8*s,lw=228*s,y=p.y+12*s,order[ICON_COUNT];int n=sorted_apps(order);char last=0;
    if(search_len){text_s(c,lx+8*s,y,245,"Best match",s);y+=24*s;}
    int any=0;
    for(int k=0;k<n;k++){
        int i=order[k];const char* label=icons[i].label;if(!matches(label))continue;any=1;
        if(!search_len&&lower(label[0])!=last){last=lower(label[0]);char h[2]={label[0],0};text_s(c,lx+8*s,y+4*s,245,h,s);y+=22*s;}
        if(y+32*s>p.y+p.h)break;
        if(hovered(lx,y,lw,32*s)||(search_len&&i==first_match()))gui_fill_rect_abs(c,lx,y,lw,32*s,236);
        app_badge(c,lx+6*s,y+4*s,24*s,icons[i].color,label[0],s);
        text_s(c,lx+40*s,y+12*s,231,label,s);
        add_hit(lx,y,lw,32*s,H_LAUNCH,i,popup_bar);y+=34*s;
    }
    if(!any)text_s(c,lx+8*s,y,245,"No apps found",s);
    if(search_len)return;
    /* Tiles. */
    static const int tiles[]={9,1,0,6,10,2};
    int tx=p.x+rail+244*s,ty=p.y+12*s;
    text_s(c,tx,ty+4*s,231,"SDOS",s);ty+=24*s;
    for(int k=0;k<6;k++){
        int i=tiles[k],x=tx+(k%2)*104*s,yy=ty+(k/2)*104*s;
        if(yy+100*s>p.y+p.h)break;
        u8 color=hovered(x,yy,100*s,100*s)?33:32;
        gui_fill_rect_abs(c,x,yy,100*s,100*s,color);
        char t[2]={icons[i].label[0],0};text_s(c,x+50*s-8*s,yy+30*s,231,t,2*s);
        char label[13];desk_copy(label,icons[i].label,sizeof(label));text_s(c,x+6*s,yy+86*s,231,label,s);
        add_hit(x,yy,100*s,100*s,H_LAUNCH,i,popup_bar);
    }
}
static void paint_start_modern(struct GuiCanvas* c,struct DeskRect p){
    int s=ui_scale(&bars[popup_bar].monitor),rail=48*s;paint_start_apps(c,p,s);
    /* On the rail: programs, and at the bottom Power and Exit. */
    static const struct {const u16* art;const char* label;int app;} rail_items[]={
        {glyph_terminal,"Terminal",0},{glyph_folder,"Files",1},{glyph_gear,"Settings",6},{glyph_power,"Power",-1},{glyph_exit,"Exit",-2}};
    for(int i=0;i<5;i++){
        int y=p.y+p.h-(5-i)*44*s,app=rail_items[i].app,hot=hovered(p.x,y,rail,44*s);
        if(hot||(app==-1&&power_open))gui_fill_rect_abs(c,p.x,y,rail,44*s,236);
        art(c,rail_items[i].art,p.x+16*s,y+14*s,s,231);
        add_hit(p.x,y,rail,44*s,app<0?H_MENU:H_LAUNCH,app<0?rail_actions[-app-1]:app,popup_bar);
        if(app==-1&&power_open)paint_power_menu(c,p.x+rail,y+44*s,s);
        else if(hot){int w=text_len(rail_items[i].label)*8*s+16*s;
            gui_fill_rect_abs(c,p.x+rail,y+10*s,w,24*s,240);text_s(c,p.x+rail+8*s,y+18*s,231,rail_items[i].label,s);}
    }
}
/* Generated wallpaper: deep blue background with a bright diagonal light
   beam. Brightness picks a step on a ramp of pure blue palette entries
   (no teal/grey cube colors), ordered dithering smooths between steps. */
static const u8 beam_ramp[]={16,17,18,19,20,26,27,33,39,75,117,153,189,231};
#define BEAM_STEPS ((int)sizeof(beam_ramp))
static void paint_beam(struct GuiCanvas* c,const struct MonitorInfo* m){
    static const u8 bayer[4][4]={{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
    int w=m->width>0?m->width:1,h=m->height>0?m->height:1,top=(BEAM_STEPS-1)*16;
    for(int y=0;y<m->height;y++){
        int v=y*1024/h;
        for(int x=0;x<m->width;x++){
            int u=x*1024/w;
            /* Background: darker at the top left, deep blue lower right. */
            int level=6+(v+u)*24/2048;                            /* steps 0.4..1.9 */
            /* Beam: centre line from lower left rising to the right; a wide
               soft glow plus a narrow bright core, fading to the right. */
            int line=900-u*45/100,d=v-line;if(d<0)d=-d;
            int fade=1024-u*7/10;
            int glow=1024-d*5;if(glow<0)glow=0;glow=glow*glow/1024;
            int core=1024-d*28;if(core<0)core=0;
            level+=(glow*112+core*72)/1024*fade/1024;
            if(level>top)level=top;
            int i=level>>4,f=level&15;if(f>bayer[y&3][x&3]&&i<BEAM_STEPS-1)i++;
            gui_put_pixel_abs(c,m->x+x,m->y+y,beam_ramp[i]);
        }
    }
}
static void search_key(const struct KernelApi* a,char key,int* launch){
    if(key==8){if(search_len)search_text[--search_len]=0;return;}
    if(key=='\n'||key=='\r'){int i=first_match();if(i>=0){*launch=i;search_len=0;search_text[0]=0;close_popup(a);}return;}
    if((u8)key>=32&&(u8)key<127&&search_len<(int)sizeof(search_text)-1){search_text[search_len++]=key;search_text[search_len]=0;}
}
