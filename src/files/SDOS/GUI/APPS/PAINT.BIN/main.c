#include "picture.h"
#include "png_write.h"
#include "../../CORE/GUI.BIN/gui_common.h"
#include "file_picker.h"
#include "user_home.h"
#include "../BROWSER.BIN/image_lib.h"

/* PAINT.BIN [picture]: PNG, JPG and WEBP are opened, PNG is saved. */
#define SIDE_W 104
#define TOP 18
#define BOTTOM 58                   /* colours and the line below them */
#define MOST 2048                   /* pixels of a side */
#define FILE_MOST (32U*1024U*1024U)
#define UNDO_MOST 24
#define UNDO_BYTES (24U*1024U*1024U)

enum Tool { PENCIL, LINE, BOX, BOX_FULL, OVAL, OVAL_FULL, FILL, TEXT, ERASER, PICK, TOOLS };
static const char* const names[TOOLS]={"Pencil","Line","Box","Full box","Oval","Full oval","Fill","Text","Eraser","Pick color"};
static const char tool_keys[]="plbBoOftec";
static const int sizes[]={1,3,6,12,24};
#define SIZES ((int)(sizeof(sizes)/sizeof(sizes[0])))
enum Action { NEW, OPEN, SAVE, SAVE_AS, UNDO, REDO, ACTIONS };
static const char* const actions[ACTIONS]={"New","Open","Save","Save as","Undo","Redo"};
enum Question { NOTHING, ASK_NAME, ASK_REPLACE, ASK_LOSE };
struct Step { struct Picture picture; };

static struct {
    const struct KernelApi* api; struct GuiCanvas canvas; struct Picture picture;
    struct Step undo[UNDO_MOST], redo[UNDO_MOST]; int undos, redos;
    int tool, size, zoom, sx, sy, changed, dirty, quit;
    u8 color, paper, buttons;
    int drawing, x0, y0, x, y; u8 ink;
    int typing, tx, ty; char text[200];
    enum Question question; int after;              /* what was asked for when something was not saved */
    char path[512], name[512], message[200];
} app;

static void say(const char* a,const char* b) {
    usize n=0;
    while(*a&&n+1<sizeof(app.message))app.message[n++]=*a++;
    while(*b&&n+1<sizeof(app.message))app.message[n++]=*b++;
    app.message[n]=0;app.dirty=1;
}
static void copy_pixels(u8* to,const u8* from,usize n){for(usize i=0;i<n;i++)to[i]=from[i];}
static usize bytes_of(const struct Picture* p){return (usize)p->w*(usize)p->h;}

/* ---- where things are ---- */
static int view_w(void){return app.canvas.view_w-SIDE_W-6;}
static int view_h(void){return app.canvas.view_h-TOP-BOTTOM;}
static int tool_y(int i){return TOP+4+i*20;}
static int size_y(void){return tool_y(TOOLS)+4;}
static int action_y(int i){return size_y()+28+i/2*20;}
static int swatch(void){return gui_max_int(6,gui_min_int(16,(app.canvas.view_w-60)/40));}
static int colors_y(void){return app.canvas.view_h-BOTTOM+6;}
/* Two rows with 40 colours: greys, then the cube in large steps, all of them exact in a PNG. */
static u8 color_at(int i) {
    if(i<8){static const u8 greys[8]={16,236,240,244,248,252,255,231};return greys[i];}
    i-=8;                                              /* 72: 12 hues in 6 shades */
    static const u8 wheel[12][3]={{5,0,0},{5,2,0},{5,4,0},{3,5,0},{0,5,0},{0,5,3},{0,5,5},{0,3,5},{0,0,5},{3,0,5},{5,0,5},{5,0,3}};
    const u8* w=wheel[i%12];int shade=i/12,v[3];
    for(int k=0;k<3;k++) {
        if(shade<4)v[k]=(w[k]*(shade+2)+2)/5;          /* dark to full */
        else v[k]=w[k]+(5-w[k])*(shade-3)/3;           /* lighter */
    }
    return (u8)(16+36*v[0]+6*v[1]+v[2]);
}

/* ---- undo ---- */
static void drop(struct Step* list,int* count){while(*count)app.api->mem_free(list[--*count].picture.pixels);}
static int keep(struct Step* list,int* count) {
    usize n=bytes_of(&app.picture);int most=(int)gui_max_int(1,gui_min_int(UNDO_MOST,(int)(UNDO_BYTES/n)));
    while(*count>=most) {
        app.api->mem_free(list[0].picture.pixels);
        for(int i=1;i<*count;i++)list[i-1]=list[i];
        --*count;
    }
    u8* p=app.api->mem_alloc(n);if(!p)return -1;
    copy_pixels(p,app.picture.pixels,n);
    list[(*count)++].picture=(struct Picture){app.picture.w,app.picture.h,p};return 0;
}
static void before_change(void) {
    drop(app.redo,&app.redos);
    if(keep(app.undo,&app.undos))say("Not enough memory to undo this.","");
    app.changed=1;app.dirty=1;
}
static void step(struct Step* from,int* count,struct Step* to,int* other) {
    if(!*count||keep(to,other))return;
    app.api->mem_free(app.picture.pixels);app.picture=from[--*count].picture;
    app.changed=1;app.dirty=1;
}

/* ---- picture and files ---- */
static void take_picture(struct Picture p) {
    drop(app.undo,&app.undos);drop(app.redo,&app.redos);
    if(app.picture.pixels)app.api->mem_free(app.picture.pixels);
    app.picture=p;app.sx=app.sy=app.changed=app.drawing=app.typing=0;app.zoom=1;app.dirty=1;
}
static int new_picture(void) {
    struct Picture p={gui_min_int(view_w(),MOST),gui_min_int(view_h(),MOST),0};
    p.pixels=app.api->mem_alloc(bytes_of(&p));if(!p.pixels){say("Not enough memory.","");return -1;}
    for(usize i=0;i<bytes_of(&p);i++)p.pixels[i]=231;
    take_picture(p);app.path[0]=0;say("","");return 0;
}
static int ends_with(const char* text,const char* end) {
    usize n=assoc_len(text),m=assoc_len(end);return n>=m&&assoc_equal(text+n-m,end);
}
static void open_picture(const char* path) {
    const struct KernelApi* a=app.api;usize size=0,got=0;
    const char* file=ends_with(path,".png")?"/SDOS/LIBS/MEDIA/IMAGE/PNG.LIB":ends_with(path,".webp")?"/SDOS/LIBS/MEDIA/IMAGE/WEBP.LIB":
        ends_with(path,".jpg")||ends_with(path,".jpeg")?"/SDOS/LIBS/MEDIA/IMAGE/JPG.LIB":0;
    if(!file){say("Paint opens PNG, JPG and WEBP.","");return;}
    if(a->fs_get_file_size(path,&size)||!size||size>FILE_MOST){say("Cannot open ",path);return;}
    u8* data=a->mem_alloc(size);if(!data){say("Not enough memory.","");return;}
    const char* why="Cannot read ";int lib=0;struct BrowserBitmap map={0,0,0,0};
    if(!a->fs_read_file(path,data,size,&got)&&got==size) {
        why="Not a picture that Paint understands: ";lib=a->lib_open(file);
        int (*version)(void)=lib>0?(int (*)(void))a->lib_get_export(lib,"image_api"):0;
        sdos_image_decode_scaled_fn decode=lib>0?(sdos_image_decode_scaled_fn)a->lib_get_export(lib,"image_decode_scaled"):0;
        sdos_image_destroy_fn destroy=lib>0?(sdos_image_destroy_fn)a->lib_get_export(lib,"image_destroy"):0;
        if(version&&version()==SDOS_IMAGE_LIB_API&&decode&&destroy&&!decode(a,data,size,MOST,MOST,&map)&&map.pixels&&
           map.width&&map.height&&map.width<=MOST&&map.height<=MOST) {
            struct Picture p={(int)map.width,(int)map.height,a->mem_alloc((usize)map.width*map.height)};
            why="Not enough memory for ";
            if(p.pixels) {
                /* On white paper: a picture here has no transparent parts. */
                for(usize i=0;i<bytes_of(&p);i++)p.pixels[i]=map.alpha&&map.alpha[i]<128U?231:map.pixels[i];
                take_picture(p);why=0;
                /* Only a PNG is saved under its own name. */
                if(assoc_copy(app.path,ends_with(path,".png")?path:"",sizeof(app.path)))app.path[0]=0;
                if(map.width==MOST||map.height==MOST){app.path[0]=0;say("Large pictures are made smaller. Save it under a new name.","");}
                else say("Opened ",path);
            }
        }
        if(destroy)destroy(a,&map);
        if(lib>0)a->lib_close(lib);
    }
    a->mem_free(data);if(why)say(why,path);
}
static int save_picture(const char* path) {
    const struct KernelApi* a=app.api;int rc=-1;
    u8* data=a->mem_alloc(png_write_bound((u32)app.picture.w,(u32)app.picture.h));
    if(!data){say("Not saved: not enough memory.","");return -1;}
    usize size=png_write(app.picture.pixels,(u32)app.picture.w,(u32)app.picture.h,data);
    if(!a->fs_write_file(path,data,size)){rc=0;app.changed=0;if(path!=app.path)assoc_copy(app.path,path,sizeof(app.path));say("Saved ",path);}
    else say("Not saved: cannot write ",path);
    a->mem_free(data);return rc;
}
/* ~/pictures/drawing-N.png, the first that does not exist. */
static void suggest_name(void) {
    char folder[400];app.name[0]=0;
    if(app.path[0]){assoc_copy(app.name,app.path,sizeof(app.name));return;}
    sdos_ensure_home(app.api);
    if(sdos_expand_home_for(app.api,SDOS_HOME "/pictures",folder,sizeof(folder)))return;
    if(!app.api->fs_is_dir(folder))app.api->fs_mkdir(folder);
    for(int i=1;i<1000;i++) {
        usize n=assoc_len(folder);assoc_copy(app.name,folder,sizeof(app.name));
        assoc_copy(app.name+n,"/drawing-",32);n+=9;
        if(i>=100)app.name[n++]=(char)('0'+i/100);
        if(i>=10)app.name[n++]=(char)('0'+i/10%10);
        app.name[n++]=(char)('0'+i%10);assoc_copy(app.name+n,".png",8);
        if(!app.api->fs_is_file(app.name))return;
    }
}
static void act(int action);
static void saved(void){int next=app.after;app.after=-1;if(next==ACTIONS)app.quit=1;else if(next>=0)act(next);}
static void name_done(void) {
    char path[512];usize n=assoc_len(app.name);
    if(!n)return;
    if(!ends_with(app.name,".png")&&n+5<sizeof(app.name))assoc_copy(app.name+n,".png",sizeof(app.name)-n);
    if(sdos_expand_home_for(app.api,app.name,path,sizeof(path))||path[0]!='/'){say("The name needs its full path, like ~/pictures/cat.png","");return;}
    if(app.question==ASK_NAME&&!assoc_equal(path,app.path)&&app.api->fs_is_file(path)){app.question=ASK_REPLACE;app.dirty=1;return;}
    app.question=NOTHING;
    if(!save_picture(path))saved();
}
/* Something that loses the picture: asks first when it is not saved. */
static int may_lose(int action) {
    if(!app.changed)return 1;
    app.after=action;app.question=ASK_LOSE;app.dirty=1;return 0;
}
static void text_end(void){if(app.typing){app.typing=0;app.dirty=1;}}
static void act(int action) {
    text_end();app.dirty=1;
    if(action==UNDO)step(app.undo,&app.undos,app.redo,&app.redos);
    if(action==REDO)step(app.redo,&app.redos,app.undo,&app.undos);
    if(action==NEW&&may_lose(NEW))new_picture();
    if(action==OPEN&&may_lose(OPEN)) {
        char path[512];
        if(gui_pick_file(app.api,&app.canvas,"Open a picture",app.api->fs_is_dir(SDOS_HOME "/pictures")?SDOS_HOME "/pictures":SDOS_HOME,path,sizeof(path),0))open_picture(path);
        app.buttons=0xff;app.dirty=1;
    }
    if(action==SAVE&&app.path[0]){if(!save_picture(app.path))saved();}
    else if(action==SAVE||action==SAVE_AS){suggest_name();app.question=ASK_NAME;}
}

/* ---- window ---- */
static void button(int x,int y,int w,int h,u8 color,const char* text) {
    gui_fill_rect(&app.canvas,x,y,w,h,color);gui_draw_text(&app.canvas,x+(w-(int)assoc_len(text)*8)/2,y+(h-8)/2,231,text);
}
static void question_place(int* x,int* y,int* w){*w=gui_min_int(app.canvas.view_w-40,600);*x=(app.canvas.view_w-*w)/2;*y=app.canvas.view_h/2-50;}
static void draw_question(void) {
    static const char* const titles[]={"","Save the picture as","This file exists already. Replace it?","The picture is not saved."};
    struct GuiCanvas* c=&app.canvas;int x,y,w;question_place(&x,&y,&w);
    gui_fill_rect(c,x-2,y-2,w+4,104,250);gui_fill_rect(c,x,y,w,100,236);gui_draw_text(c,x+12,y+14,231,titles[app.question]);
    if(app.question!=ASK_LOSE) {
        int columns=(w-40)/8;usize n=assoc_len(app.name);
        gui_fill_rect(c,x+12,y+32,w-24,20,232);
        const char* end=app.name+(n>(usize)columns-1?n-(usize)columns+1:0);gui_draw_text(c,x+18,y+38,231,end);
        if(app.question==ASK_NAME)gui_draw_text(c,x+18+(int)assoc_len(end)*8,y+38,231,"_");
    }
    button(x+12,y+66,110,24,28,app.question==ASK_REPLACE?"Replace":"Save");
    if(app.question==ASK_LOSE)button(x+134,y+66,120,24,124,"Don't save");
    button(x+w-122,y+66,110,24,60,"Cancel");
}
static void draw(void) {
    struct GuiCanvas* c=&app.canvas;char title[600]="Paint - ";
    const char* file=app.path;for(const char* p=app.path;*p;p++)if(*p=='/')file=p+1;
    assoc_copy(title+8,*file?file:"new picture",512);if(app.changed){usize n=assoc_len(title);title[n]='*';title[n+1]=0;}
    gui_clear(c,235);gui_window_draw_standard(c,0,0,c->view_w,c->view_h,title,235,60);
    for(int i=0;i<TOOLS;i++)button(6,tool_y(i),SIDE_W-10,18,i==app.tool?34:238,names[i]);
    for(int i=0;i<SIZES;i++) {
        int x=6+i*19;gui_fill_rect(c,x,size_y(),18,22,i==app.size?34:238);
        struct Picture all={c->screen_w,c->screen_h,c->fb};picture_dot(&all,x+8,size_y()+10,gui_min_int(sizes[i]+(i<3),16),231);
    }
    for(int i=0;i<ACTIONS;i++) {
        int off=(i==UNDO&&!app.undos)||(i==REDO&&!app.redos);
        if(i==SAVE_AS)button(6+47,action_y(i),47,18,60,"As...");else button(6+i%2*47,action_y(i),i%2?47:46,18,off?237:60,actions[i]);
    }
    /* The picture, and grey where it ends. */
    int ox=SIDE_W,oy=TOP,w=view_w(),h=view_h();
    for(int y=0;y<h;y++) {
        u8* row=c->fb+(usize)(oy+y)*(usize)c->screen_w+ox;int py=app.sy+y/app.zoom;
        const u8* from=py<app.picture.h?app.picture.pixels+(usize)py*(usize)app.picture.w:0;
        for(int x=0;x<w;x++){int px=app.sx+x/app.zoom;row[x]=from&&px<app.picture.w?from[px]:240;}
    }
    int s=swatch(),cy=colors_y();
    gui_fill_rect(c,6,cy,24,24,231);gui_fill_rect(c,7,cy+1,22,22,app.paper);gui_fill_rect(c,7,cy+1,14,14,app.color);
    for(int i=0;i<80;i++)gui_fill_rect(c,40+i%40*s,cy+i/40*(s+1),s-1,s,color_at(i));
    char line[240];int columns=(c->view_w-20)/8;if(columns>239)columns=239;
    const char* text=app.message[0]?app.message:app.typing?"Type the text. Enter ends it, Backspace deletes.":
        "Right button: second color. Arrows move, + and - zoom. Ctrl+Z undo, Ctrl+Y redo, Ctrl+S save.";
    int n=0;while(text[n]&&n<columns){line[n]=text[n];n++;}
    line[n]=0;gui_draw_text(c,8,c->view_h-14,250,line);
    if(app.question)draw_question();
    gui_present(c);
}

/* ---- drawing with the mouse ---- */
static void restore(void) {
    /* The picture as it was when the button went down: shapes and text are drawn anew each time. */
    if(app.undos){const struct Picture* p=&app.undo[app.undos-1].picture;if(p->w==app.picture.w&&p->h==app.picture.h)copy_pixels(app.picture.pixels,p->pixels,bytes_of(p));}
}
static void draw_text(void) {
    struct GuiCanvas c=app.canvas;
    restore();
    c.fb=app.picture.pixels;c.managed=0;c.use_backbuffer=1;c.clip_enabled=0;
    c.view_w=c.screen_w=app.picture.w;c.view_h=c.screen_h=app.picture.h;
    static const int heights[SIZES]={8,16,24,32,48};
    gui_draw_text_px(&c,app.tx,app.ty,app.color,app.text,heights[app.size]);app.dirty=1;
}
static void stroke(void) {
    int size=sizes[app.size],t=app.tool;
    if(t==PENCIL||t==ERASER)picture_line(&app.picture,app.x0,app.y0,app.x,app.y,t==ERASER?size*2:size,app.ink);
    else {
        restore();
        if(t==LINE)picture_line(&app.picture,app.x0,app.y0,app.x,app.y,size,app.ink);
        else picture_shape(&app.picture,app.x0,app.y0,app.x,app.y,t==OVAL||t==OVAL_FULL,t==BOX_FULL||t==OVAL_FULL,size,app.ink);
    }
    if(t==PENCIL||t==ERASER){app.x0=app.x;app.y0=app.y;}
    app.dirty=1;
}
static void press(int x,int y,int second) {
    u8 ink=second?app.paper:app.color;
    text_end();app.message[0]=0;app.dirty=1;
    if(x<0||y<0||x>=app.picture.w||y>=app.picture.h)return;
    if(app.tool==PICK) {
        u8 found=app.picture.pixels[(usize)y*(usize)app.picture.w+(usize)x];if(second)app.paper=found;else app.color=found;
    } else if(app.tool==FILL) {
        u32* room=app.api->mem_alloc(bytes_of(&app.picture)*sizeof(u32));
        if(!room){say("Not enough memory to fill.","");return;}
        before_change();picture_fill(&app.picture,x,y,ink,room);app.api->mem_free(room);
    } else if(app.tool==TEXT) {
        before_change();
        if(app.undos){app.typing=1;app.tx=x;app.ty=y;app.text[0]=0;}
    } else {
        int had=app.undos;before_change();
        if(!app.undos&&!had&&app.tool!=PENCIL&&app.tool!=ERASER)return;   /* shapes need the copy */
        app.ink=app.tool==ERASER?app.paper:ink;app.drawing=1;app.x0=app.x=x;app.y0=app.y=y;stroke();
    }
}
static void click(int x,int y,int second) {
    app.dirty=1;
    for(int i=0;i<TOOLS;i++)if(gui_in_rect(x,y,6,tool_y(i),SIDE_W-10,18)){text_end();app.tool=i;app.message[0]=0;}
    for(int i=0;i<SIZES;i++)if(gui_in_rect(x,y,6+i*19,size_y(),18,22)){app.size=i;if(app.typing)draw_text();}
    for(int i=0;i<ACTIONS;i++)if(gui_in_rect(x,y,6+i%2*47,action_y(i),46,18)){act(i);return;}
    int s=swatch(),cy=colors_y();
    if(gui_in_rect(x,y,6,cy,24,24)){u8 old=app.color;app.color=app.paper;app.paper=old;if(app.typing)draw_text();}
    if(gui_in_rect(x,y,40,cy,40*s,2*(s+1))) {
        u8 chosen=color_at((x-40)/s+(y-cy)/(s+1)*40);if(second)app.paper=chosen;else app.color=chosen;
        if(app.typing)draw_text();
    }
}
static void question_click(int px,int py) {
    int x,y,w;question_place(&x,&y,&w);app.dirty=1;
    if(gui_in_rect(px,py,x+12,y+66,110,24)) {
        if(app.question==ASK_LOSE){int next=app.after;app.question=NOTHING;act(SAVE);if(app.question==ASK_NAME)app.after=next;}
        else name_done();
    } else if(app.question==ASK_LOSE&&gui_in_rect(px,py,x+134,y+66,120,24)) {app.question=NOTHING;app.changed=0;saved();}
    else if(gui_in_rect(px,py,x+w-122,y+66,110,24)){app.question=NOTHING;app.after=-1;}
}

static void scroll(int dx,int dy) {
    app.sx=gui_max_int(0,gui_min_int(app.sx+dx,app.picture.w-view_w()/app.zoom));
    app.sy=gui_max_int(0,gui_min_int(app.sy+dy,app.picture.h-view_h()/app.zoom));app.dirty=1;
}
static void edit(char* text,usize room,char k) {
    usize n=assoc_len(text);
    if(k=='\b'){if(n)text[n-1]=0;}
    else if((u8)k>=32&&(u8)k<127&&n+1<room){text[n]=k;text[n+1]=0;}
}
static void key(char k) {
    app.dirty=1;
    if(app.question) {
        int enter=k=='\r'||k=='\n';
        if(k==27){app.question=NOTHING;app.after=-1;}
        else if(app.question==ASK_LOSE){if(enter){int x,y,w;question_place(&x,&y,&w);question_click(x+20,y+70);}}
        else if(enter)name_done();
        else if(app.question==ASK_NAME)edit(app.name,sizeof(app.name)-5,k);
        return;
    }
    if(k==26)act(UNDO);
    else if(k==25)act(REDO);
    else if(k==19)act(SAVE);
    else if(k==15)act(OPEN);
    else if(k==14)act(NEW);
    else if(app.typing) {
        if(k=='\r'||k=='\n'||k==27)text_end();
        else{edit(app.text,sizeof(app.text),k);draw_text();}
    } else if(k==27){if(may_lose(ACTIONS))app.quit=1;}
    else if(k==KEY_LEFT)scroll(-32,0);
    else if(k==KEY_RIGHT)scroll(32,0);
    else if(k==KEY_UP)scroll(0,-32);
    else if(k==KEY_DOWN)scroll(0,32);
    else if(k=='+'||k=='='){if(app.zoom<8)app.zoom*=2;scroll(0,0);}
    else if(k=='-'){if(app.zoom>1)app.zoom/=2;scroll(0,0);}
    else if(k>='1'&&k<'1'+SIZES)app.size=k-'1';
    else for(int i=0;i<TOOLS;i++)if(k==tool_keys[i])app.tool=i;
}
static void mouse(void) {
    struct GuiMouseInput m;const u8 both=MOUSE_BTN_LEFT|MOUSE_BTN_RIGHT;
    if(gui_mouse_sample(&app.canvas,app.api,app.buttons,&m))return;
    u8 pressed=(u8)(m.buttons&~app.buttons&both);app.buttons=m.buttons;
    int x=m.view_x,y=m.view_y,px=app.sx+(x-SIDE_W)/app.zoom,py=app.sy+(y-TOP)/app.zoom;
    if(app.drawing) {
        if(!(m.buttons&both)){app.drawing=0;return;}
        if(!x&&!y)return;                                  /* the pointer belongs to another window now */
        px=gui_max_int(-64,gui_min_int(px,app.picture.w+64));py=gui_max_int(-64,gui_min_int(py,app.picture.h+64));
        if(px!=app.x||py!=app.y){app.x=px;app.y=py;stroke();}
        return;
    }
    if(!pressed)return;
    int second=!(pressed&MOUSE_BTN_LEFT);
    if(!second&&gui_window_hit_close(x,y,0,0,app.canvas.view_w)){if(app.question)app.question=NOTHING;text_end();if(may_lose(ACTIONS))app.quit=1;return;}
    if(app.question){if(!second)question_click(x,y);return;}
    if(gui_in_rect(x,y,SIDE_W,TOP,view_w(),view_h()))press(px,py,second);else click(x,y,second);
}
static void icon(void) {
    static struct DeskLabel label;assoc_copy(label.name,"Paint",sizeof(label.name));label.has_icon=1;
    static const u32 dots[4]={0xffe03030U,0xfff0c020U,0xff30a040U,0xff3070e0U};
    for(int y=0;y<DESK_ICON_SIDE;y++)for(int x=0;x<DESK_ICON_SIDE;x++) {
        int dx=2*x-31,dy=2*y-31;u32 v=dx*dx+dy*dy*5/4<=900?0xffead8b8U:0;
        for(int i=0;i<4;i++){int ex=x-(8+i%2*14),ey=y-(10+i/2*10);if(ex*ex+ey*ey<=10)v=dots[i];}
        label.icon[y*DESK_ICON_SIDE+x]=v;
    }
    app.api->desktop_control(DESK_LABEL,&label,sizeof(label));
}
void app_main(const struct KernelApi* a) {
    if(!a->desktop_start||!a->desktop_control||!a->window_surface||!a->uptime_ms){a->print("Paint needs the desktop.\n");return;}
    app.api=a;
    u32 began=a->uptime_ms();int rc;
    do{rc=a->desktop_start(DESKTOP_CONNECT);if(rc>0)gui_idle(a);}while(rc>0&&a->uptime_ms()-began<5000U);
    if(rc){a->print("Paint needs the desktop. Type GUI to start it.\n");return;}
    a->desktop_control(DESK_DETACH_CONSOLE,0,0);
    struct DeskRect size={0,0,0,0};
    if(!a->desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size))) {
        size.w=gui_max_int(520,gui_min_int(size.w-120,1100));size.h=gui_max_int(380,gui_min_int(size.h-140,760));
        a->desktop_control(DESK_SURFACE_SIZE,&size,sizeof(size));
    }
    gui_canvas_init(&app.canvas,a,520,380);
    app.color=16;app.paper=231;app.size=1;app.zoom=1;app.buttons=0xff;app.after=-1;
    if(app.canvas.managed&&!new_picture()) {
        icon();
        const char* line=a->get_command_line?a->get_command_line():"";char path[512],full[512];
        if(line&&*line&&!assoc_copy(path,line,sizeof(path))) {
            usize n=assoc_len(path);char* p=path;
            if(n>1&&*p=='"'&&p[n-1]=='"'){p[n-1]=0;p++;}
            if(sdos_expand_home_for(a,p,full,sizeof(full)))say("Cannot open ",p);else open_picture(full);
        }
        while(!app.quit&&a->desktop_start(DESKTOP_EXIT_PENDING)<=0) {
            for(int i=0;i<32&&!app.quit;i++){char k=a->read_char_nonblock();if(!k)break;key(k);}
            if(!app.quit)mouse();
            if(app.dirty&&!app.quit){app.dirty=0;draw();}
            gui_idle(a);
        }
    }
    drop(app.undo,&app.undos);drop(app.redo,&app.redos);
    if(app.picture.pixels)a->mem_free(app.picture.pixels);
    gui_canvas_close(&app.canvas);a->desktop_start(DESKTOP_DISCONNECT);
}
