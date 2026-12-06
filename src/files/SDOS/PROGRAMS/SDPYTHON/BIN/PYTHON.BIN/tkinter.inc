enum { TK_NEW = B_TK_FIRST, TK_NEW_FRAME, TK_NEW_LABEL, TK_NEW_BUTTON, TK_NEW_ENTRY, TK_NEW_VAR,
    TK_TITLE, TK_GEOMETRY, TK_PACK, TK_PLACE, TK_CONFIG, TK_CGET, TK_GET, TK_SET,
    TK_INSERT, TK_DELETE, TK_FOCUS, TK_INVOKE, TK_DESTROY, TK_QUIT, TK_LOOP, TK_UPDATE,
    TK_AFTER, TK_CANCEL, TK_FORGET, TK_EXISTS, TK_PROTOCOL };
struct TkWidget {
    int kind, parent, alive, layout, x, y, width, height, padx, pady, side, fill;
    int reqw, reqh, variable, cursor, disabled, place_w, place_h;
    unsigned char bg, fg;
    char text[PY_TK_TEXT], show;
    Value command;
};
struct TkTimer { unsigned due, id; Value callback; };
struct TkState {
    struct TkWidget widgets[PY_TK_WIDGETS];
    struct TkTimer timers[32];
    struct PyTkScene scene;
    void* session;
    unsigned count, next_timer, now;
    int screen_w, screen_h, alive, quit, busy, dirty, focused, pressed;
    int prev_left, mx, my, dragging, drag_x, drag_y;
    Value close_command;
};
static int tk_eq(const char* a, const char* b) { return py_equal_text(a, py_length(a), b, py_length(b)); }
static int tk_key(Runtime* r, Node* name, char key[64]) {
    if (!name || name->length >= 64) {fail(r,"TypeError","invalid Tk keyword");return 0;}
    for(unsigned i=0;i<name->length;i++)key[i]=name->text[i];
    key[name->length]=0;return 1;
}
static int tk_min(int a, int b) { return a < b ? a : b; }
static int tk_max(int a, int b) { return a > b ? a : b; }
static int tk_inside(struct PyTkRect b, int x, int y) { return x >= b.x && y >= b.y && x < b.x+b.w && y < b.y+b.h; }
static struct PyTkRect tk_intersect(struct PyTkRect a, struct PyTkRect b) {
    int x = tk_max(a.x,b.x), y = tk_max(a.y,b.y);
    return (struct PyTkRect){x,y,tk_max(0,tk_min(a.x+a.w,b.x+b.w)-x),tk_max(0,tk_min(a.y+a.h,b.y+b.h)-y)};
}
static int tk_text(Runtime* r, char* dest, Value value) {
    const char* text;
    if (!c_text(r, value, &text)) return 0;
    unsigned n = py_length(text);
    if (n >= PY_TK_TEXT) { fail(r, "ValueError", "Tk text exceeds 1023 bytes"); return 0; }
    for (unsigned i = 0; i <= n; i++) dest[i] = text[i];
    return 1;
}
static int tk_number(Runtime* r, Value v, int maximum) {
    if (!integral(v) || v.number < 0 || v.number > maximum) {
        fail(r, "ValueError", "Tk dimension/index is out of range"); return 0;
    }
    return v.number;
}
static int tk_callable(Value v) { return v.type == V_FUNCTION || v.type == V_METHOD || v.type == V_BUILTIN || v.type == V_NATIVE || v.type == V_INSTANCE; }
static struct TkWidget* tk_widget(Runtime* r, Value v) {
    if (!r->tk || !r->tk->alive || v.type != V_WIDGET || v.number < 0 || (unsigned)v.number >= r->tk->count || !r->tk->widgets[v.number].alive) {
        fail(r, "RuntimeError", "Tk widget has been destroyed or is invalid"); return 0;
    }
    return &r->tk->widgets[v.number];
}
static const char* tk_content(struct TkState* t, struct TkWidget* w) {
    return w->variable >= 0 ? t->widgets[w->variable].text : w->text;
}
static int tk_color(Runtime* r, Value v) {
    const char* s; if (!c_text(r,v,&s)) return 0;
    static const char* names[] = {"black","white","red","green","blue","yellow","gray","grey","navy","cyan","magenta"};
    static const int colors[] = {0,231,196,46,21,226,248,248,18,51,201};
    for (unsigned i=0;i<sizeof(colors)/sizeof(colors[0]);i++) if (tk_eq(s,names[i])) return colors[i];
    if (s[0]=='#' && py_length(s)==7) {
        unsigned rgb=0;
        for(int i=1;i<7;i++) {
            char c=s[i]; int d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;
            if(d<0) { fail(r,"ValueError","invalid Tk color"); return 0; } rgb=rgb*16+(unsigned)d;
        }
        return 16+36*((((rgb>>16)&255)*5+127)/255)+6*((((rgb>>8)&255)*5+127)/255)+((rgb&255)*5+127)/255;
    }
    fail(r,"ValueError","unsupported Tk color name (use #RRGGBB)"); return 0;
}
static void tk_option(Runtime* r, struct TkWidget* w, const char* key, Value v) {
    if(v.type==V_NONE) return;
    if(tk_eq(key,"text") || (w->kind==TK_VARIABLE && tk_eq(key,"value"))) tk_text(r,w->text,v);
    else if(tk_eq(key,"command") && w->kind==TK_BUTTON) {
        if(!tk_callable(v)) fail(r,"TypeError","command must be callable"); else w->command=v;
    } else if(tk_eq(key,"width")) w->width=tk_number(r,v,4096);
    else if(tk_eq(key,"height")) w->height=tk_number(r,v,4096);
    else if(tk_eq(key,"bg") || tk_eq(key,"background")) w->bg=(unsigned char)tk_color(r,v);
    else if(tk_eq(key,"fg") || tk_eq(key,"foreground")) w->fg=(unsigned char)tk_color(r,v);
    else if(tk_eq(key,"textvariable")) {
        struct TkWidget* variable=tk_widget(r,v);
        if(variable && variable->kind!=TK_VARIABLE) fail(r,"TypeError","textvariable requires StringVar");
        else if(variable) w->variable=v.number;
    } else if(tk_eq(key,"show") && w->kind==TK_ENTRY) {
        const char* s; if(c_text(r,v,&s)) { if(py_length(s)>1) fail(r,"ValueError","show requires one character"); else w->show=*s; }
    } else if(tk_eq(key,"state")) {
        const char* s; if(c_text(r,v,&s)) {
            if(!tk_eq(s,"normal") && !tk_eq(s,"disabled")) fail(r,"ValueError","state must be normal or disabled");
            else w->disabled=tk_eq(s,"disabled");
        }
    } else fail(r,"NotImplementedError","unsupported Tk widget option");
}
static Value tk_value(Runtime* r, int index) {
    Value v=object(r,V_WIDGET); if(!r->failed) {v.number=index;v.object->start=index;} return v;
}
void py_tk_close(Runtime* r) {
    if(r->tk && r->tk->session) {
        const struct PyGuiHost* h=r->host->services->gui;
        h->close(r->host->context,r->tk->session); r->tk->session=0;
    }
}
static void tk_destroy(Runtime* r, int index) {
    struct TkState* t=r->tk;
    t->widgets[index].alive=0;
    for(unsigned i=(unsigned)index+1;i<t->count;i++) if(!t->widgets[t->widgets[i].parent].alive && t->widgets[i].kind!=TK_VARIABLE) t->widgets[i].alive=0;
    if(index==0) { t->alive=0; py_tk_close(r); }
    t->dirty=1;
}
static void tk_measure(struct TkState* t) {
    for(int i=(int)t->count-1;i>0;i--) {
        struct TkWidget* w=&t->widgets[i];
        int chars=0, line=0, lines=1;
        for(const char* s=tk_content(t,w);*s;s++) { if(*s=='\n') {chars=tk_max(chars,line);line=0;lines++;} else line++; }
        chars=tk_max(chars,line);
        w->reqw=tk_min(4096,w->width?w->width*(w->kind==TK_FRAME?1:8):w->kind==TK_ENTRY?168:chars*8+16);
        w->reqh=tk_min(4096,w->height?w->height*(w->kind==TK_FRAME?1:12):lines*12+10);
        if(w->kind==TK_FRAME) {
            int width=0,height=0;
            for(unsigned j=(unsigned)i+1;j<t->count;j++) {
                struct TkWidget* child=&t->widgets[j];
                if(child->parent!=i || !child->alive || !child->layout) continue;
                if(child->layout==2) {width=tk_max(width,child->x+child->reqw);height=tk_max(height,child->y+child->reqh);}
                else if(child->side<2) {width=tk_max(width,child->reqw+2*child->padx);height+=child->reqh+2*child->pady;}
                else {width+=child->reqw+2*child->padx;height=tk_max(height,child->reqh+2*child->pady);}
            }
            if(!w->width) w->reqw=tk_min(4096,width+4);
            if(!w->height) w->reqh=tk_min(4096,height+4);
        }
    }
}
static void tk_layout_children(struct TkState* t,int parent,struct PyTkRect area,struct PyTkRect clip) {
    struct PyTkRect remaining=area;
    for(unsigned i=(unsigned)parent+1;i<t->count;i++) {
        struct TkWidget* w=&t->widgets[i]; struct PyTkPaint* p=&t->scene.widgets[i];
        if(w->parent!=parent || !w->alive || !w->layout || w->kind==TK_VARIABLE) continue;
        struct PyTkRect box={area.x+w->x,area.y+w->y,w->reqw,w->reqh};
        if(w->layout==2) {if(w->place_w)box.w=w->place_w;if(w->place_h)box.h=w->place_h;}
        if(w->layout==1) {
            int width=tk_max(0,remaining.w-2*w->padx),height=tk_max(0,remaining.h-2*w->pady);
            box.w=tk_min(w->reqw,width); box.h=tk_min(w->reqh,height);
            if(w->side<2) {
                if(w->fill&1) box.w=width;
                box.x=remaining.x+(remaining.w-box.w)/2;
                box.y=w->side==0?remaining.y+w->pady:remaining.y+remaining.h-w->pady-box.h;
                int used=tk_min(remaining.h,box.h+2*w->pady);
                remaining.h-=used; if(w->side==0) remaining.y+=used;
            } else {
                if(w->fill&2) box.h=height;
                box.y=remaining.y+(remaining.h-box.h)/2;
                box.x=w->side==2?remaining.x+w->padx:remaining.x+remaining.w-w->padx-box.w;
                int used=tk_min(remaining.w,box.w+2*w->padx);
                remaining.w-=used; if(w->side==2) remaining.x+=used;
            }
        }
        p->box=box; p->clip=tk_intersect(box,clip); p->visible=p->clip.w>0&&p->clip.h>0;
        p->kind=w->kind; p->bg=w->bg;p->fg=w->fg;p->text=tk_content(t,w);p->show=w->show;
        p->disabled=w->disabled;p->focused=t->focused==(int)i;p->pressed=t->pressed==(int)i;
        w->cursor=tk_min(w->cursor,(int)py_length(p->text));p->cursor=w->cursor;
        if(w->kind==TK_FRAME && p->visible) {
            struct PyTkRect child={box.x+2,box.y+2,tk_max(0,box.w-4),tk_max(0,box.h-4)};
            tk_layout_children(t,(int)i,child,tk_intersect(child,clip));
        }
    }
}
static void tk_layout(struct TkState* t) {
    for(unsigned i=0;i<t->count;i++) t->scene.widgets[i].visible=0;
    tk_measure(t);
    struct PyTkRect win=t->scene.window;
    struct PyTkRect body={win.x+8,win.y+24,win.w-16,win.h-32};
    t->scene.count=t->count;t->scene.title=t->widgets[0].text;t->scene.bg=t->widgets[0].bg;
    tk_layout_children(t,0,body,body);
}
static Value tk_callback(Runtime* r,Value callback) {
    Node* names[PY_ARGS_MAX]={0};
    if(callback.type==V_NONE) return none;
    if(!enter(r)) return none;
    Value result=invoke(r,callback,0,names,0);r->depth--;return result;
}
static void tk_edit(struct TkState* t,int id,int start,int end,const char* insert) {
    struct TkWidget* w=&t->widgets[id];
    char* text=w->variable>=0?t->widgets[w->variable].text:w->text;
    int len=(int)py_length(text),n=(int)py_length(insert);
    if(start<0) start=0;
    if(start>len) start=len;
    if(end<start) end=start;
    if(end>len) end=len;
    if(len-(end-start)+n>=PY_TK_TEXT) return;
    if(n>end-start) for(int i=len;i>=end;i--) text[i+n-(end-start)]=text[i];
    else for(int i=end;i<=len;i++) text[i+n-(end-start)]=text[i];
    for(int i=0;i<n;i++) text[start+i]=insert[i];
    w->cursor=start+n;t->dirty=1;
}
static int tk_pump(Runtime* r) {
    struct TkState* t=r->tk; const struct PyGuiHost* host=r->host->services->gui;
    struct PyTkEvent event={0};
    if(host->poll(r->host->context,t->session,&event)) {fail(r,"RuntimeError","Tk input backend failed");return 0;}
    t->now=event.ms;
    tk_layout(t);
    if(event.x!=t->mx || event.y!=t->my || event.left!=t->prev_left) t->dirty=1;
    t->mx=event.x;t->my=event.y;
    struct PyTkRect win=t->scene.window;
    int pressed=event.left&&!t->prev_left,released=!event.left&&t->prev_left;
    t->prev_left=event.left;
    if(pressed) {
        t->pressed=-1;
        if(tk_inside((struct PyTkRect){win.x+win.w-12,win.y+4,8,8},event.x,event.y)) {
            if(t->close_command.type!=V_NONE) tk_callback(r,t->close_command); else tk_destroy(r,0);
        } else if(tk_inside((struct PyTkRect){win.x+2,win.y+2,win.w-4,12},event.x,event.y)) {
            t->dragging=1;t->drag_x=event.x-win.x;t->drag_y=event.y-win.y;
        } else for(int i=(int)t->count-1;i>0;i--) {
            struct PyTkPaint* p=&t->scene.widgets[i];struct TkWidget* w=&t->widgets[i];
            if(!p->visible || p->disabled || !tk_inside(p->clip,event.x,event.y)) continue;
            if(w->kind==TK_ENTRY || w->kind==TK_BUTTON) {
                t->focused=i;t->pressed=i;
                if(w->kind==TK_ENTRY) w->cursor=(int)py_length(tk_content(t,w));
                break;
            }
        }
    }
    if(!t->alive || r->failed) return 0;
    if(t->dragging && event.left) {
        t->scene.window.x=tk_max(0,tk_min(t->screen_w-win.w,event.x-t->drag_x));
        t->scene.window.y=tk_max(0,tk_min(t->screen_h-win.h,event.y-t->drag_y));
    }
    if(released) {
        t->dragging=0;int id=t->pressed;t->pressed=-1;
        if(id>0 && t->widgets[id].alive && t->widgets[id].kind==TK_BUTTON && !t->widgets[id].disabled &&
            tk_inside(t->scene.widgets[id].clip,event.x,event.y)) tk_callback(r,t->widgets[id].command);
    }
    if(!t->alive || r->failed) return 0;
    int key=event.key;
    if(key==27) tk_destroy(r,0);
    else if(key==9) {
        for(unsigned j=1;j<t->count;j++) {
            int i=(t->focused+(int)j)%(int)t->count;
            if(t->scene.widgets[i].visible && !t->widgets[i].disabled && (t->widgets[i].kind==TK_ENTRY || t->widgets[i].kind==TK_BUTTON)) {t->focused=i;break;}
        }
    } else if(t->focused>0) {
        struct TkWidget* w=&t->widgets[t->focused];
        if(w->alive && !w->disabled && t->scene.widgets[t->focused].visible) {
            if(w->kind==TK_BUTTON && (key==13 || key==10 || key==32)) tk_callback(r,w->command);
            if(w->kind==TK_ENTRY) {
                int len=(int)py_length(tk_content(t,w));
                if(key==3 && w->cursor>0) w->cursor--;
                else if(key==4 && w->cursor<len) w->cursor++;
                else if(key==8 && w->cursor>0) tk_edit(t,t->focused,w->cursor-1,w->cursor,"");
                else if(key==127 && w->cursor<len) tk_edit(t,t->focused,w->cursor,w->cursor+1,"");
                else if(key>=32 && key<127) {char text[2]={(char)key,0};tk_edit(t,t->focused,w->cursor,w->cursor,text);}
            }
        }
    }
    if(key) t->dirty=1;
    unsigned frontier=t->next_timer;
    for(unsigned i=0;i<32 && t->alive && !t->quit && !r->failed;i++) {
        struct TkTimer timer=t->timers[i];
        if(timer.id && timer.id<=frontier && (int)(t->now-timer.due)>=0) {t->timers[i].id=0;tk_callback(r,timer.callback);}
    }
    if(t->dirty && t->alive && !r->failed) {tk_layout(t);host->draw(r->host->context,t->session,&t->scene);t->dirty=0;}
    return t->alive && !r->failed;
}
static Value tk_attr(Runtime* r,Value widget,const char* name,unsigned length) {
    static const char* methods[]={"title","geometry","pack","place","configure","cget","get","set","insert","delete","focus_set","invoke","destroy","quit","mainloop","update","after","after_cancel","pack_forget","winfo_exists","protocol"};
    for(unsigned i=0;i<sizeof(methods)/sizeof(methods[0]);i++) if(py_equal_text(name,length,methods[i],py_length(methods[i])))
        return (Value){V_BUILTIN,TK_TITLE+(int)i,widget.object,0};
    fail(r,"AttributeError","unsupported Tk method");return none;
}
static Value tk_call(Runtime* r,Value f,Value* args,Node** names,unsigned count) {
    int id=f.number;
    if(id>=TK_NEW && id<=TK_NEW_VAR) {
        if(id==TK_NEW) {
            if(!argc_check(r,count,0,0)) return none;
            const struct PyGuiHost* h=services(r)?services(r)->gui:0;
            if(!h || !h->open || !h->close || !h->poll || !h->draw || !h->milliseconds) {fail(r,"RuntimeError","Tk graphics backend unavailable");return none;}
            if(r->tk) {fail(r,"RuntimeError","one Tk root is supported per script");return none;}
            r->tk=py_alloc(r,sizeof(struct TkState));if(r->failed)return none;
            struct TkState* t=r->tk;t->focused=0;t->pressed=-1;t->mx=t->my=-1;
            if(h->open(r->host->context,&t->session,&t->screen_w,&t->screen_h) || !t->session) {fail(r,"RuntimeError","could not open Tk graphics");return none;}
            if(t->screen_w<80 || t->screen_h<80) {py_tk_close(r);fail(r,"RuntimeError","display is too small for Tk");return none;}
            int w=tk_min(420,t->screen_w),height=tk_min(280,t->screen_h);
            t->scene.window=(struct PyTkRect){(t->screen_w-w)/2,(t->screen_h-height)/2,w,height};t->alive=1;
        } else if(!count || (names && names[0])) {fail(r,"TypeError","Tk widget requires a positional master");return none;}
        struct TkState* t=r->tk;
        int parent=0;
        if(id!=TK_NEW) {
            struct TkWidget* master=tk_widget(r,args[0]);if(!master)return none;
            if(master->kind!=TK_ROOT && master->kind!=TK_FRAME) {fail(r,"TypeError","master must be Tk or Frame");return none;}parent=args[0].number;
        }
        if(t->count>=PY_TK_WIDGETS) {fail(r,"MemoryError","Tk supports 128 widgets/variables per run");return none;}
        int index=(int)t->count++;struct TkWidget* w=&t->widgets[index];
        w->kind=id-TK_NEW;w->parent=parent;w->alive=1;w->variable=-1;w->bg=w->kind==TK_ENTRY?231:252;w->fg=0;
        if(id==TK_NEW) {w->text[0]='T';w->text[1]='k';}
        for(unsigned i=1;i<count && !r->failed;i++) {
            if(!names[i]) fail(r,"TypeError","widget options must be keyword arguments");
            else {char key[64];if(tk_key(r,names[i],key))tk_option(r,w,key,args[i]);}
        }
        t->dirty=1;return tk_value(r,index);
    }
    if(!f.object || !r->tk) {fail(r,"RuntimeError","invalid Tk method");return none;}
    struct TkState* t=r->tk;int index=f.object->start;
    if(id==TK_EXISTS) {if(!argc_check(r,count,0,0))return none;return boolean(t->alive&&t->widgets[index].alive);}
    struct TkWidget* w=tk_widget(r,(Value){V_WIDGET,index,f.object,0});if(!w)return none;
    if(id==TK_PACK || id==TK_PLACE || id==TK_CONFIG) {
        if(id!=TK_CONFIG && (w->kind==TK_ROOT || w->kind==TK_VARIABLE)) {fail(r,"TypeError","this object cannot be placed");return none;}
        for(unsigned i=0;i<count && !r->failed;i++) {
            if(!names[i]) {fail(r,"TypeError","layout/configure expects keyword arguments");break;}
            char key[64];if(!tk_key(r,names[i],key))break;Value v=args[i];if(v.type==V_NONE)continue;
            if(id==TK_CONFIG) tk_option(r,w,key,v);
            else if(id==TK_PLACE && tk_eq(key,"x")) w->x=tk_number(r,v,4096);
            else if(id==TK_PLACE && tk_eq(key,"y")) w->y=tk_number(r,v,4096);
            else if(id==TK_PLACE && tk_eq(key,"width")) w->place_w=tk_number(r,v,4096);
            else if(id==TK_PLACE && tk_eq(key,"height")) w->place_h=tk_number(r,v,4096);
            else if(id==TK_PACK && tk_eq(key,"padx")) w->padx=tk_number(r,v,1024);
            else if(id==TK_PACK && tk_eq(key,"pady")) w->pady=tk_number(r,v,1024);
            else if(id==TK_PACK && tk_eq(key,"side")) {
                const char* s;if(c_text(r,v,&s)) {
                    if(tk_eq(s,"top"))w->side=0;else if(tk_eq(s,"bottom"))w->side=1;else if(tk_eq(s,"left"))w->side=2;else if(tk_eq(s,"right"))w->side=3;else fail(r,"ValueError","invalid pack side");
                }
            } else if(id==TK_PACK && tk_eq(key,"fill")) {
                const char* s;if(c_text(r,v,&s)) {
                    if(tk_eq(s,"none"))w->fill=0;else if(tk_eq(s,"x"))w->fill=1;else if(tk_eq(s,"y"))w->fill=2;else if(tk_eq(s,"both"))w->fill=3;else fail(r,"ValueError","invalid pack fill");
                }
            } else fail(r,"NotImplementedError","unsupported Tk layout option");
        }
        if(id!=TK_CONFIG && !r->failed) w->layout=id==TK_PACK?1:2;
        t->dirty=1;return none;
    }
    for(unsigned i=0;i<count;i++) if(names[i]) {fail(r,"TypeError","Tk method takes positional arguments");return none;}
    if(id==TK_TITLE || id==TK_GEOMETRY) {
        if(w->kind!=TK_ROOT || !argc_check(r,count,0,1)) {fail(r,"TypeError","window method requires Tk root");return none;}
        if(!count && id==TK_TITLE)return string(r,w->text,py_length(w->text));
        if(!count) {fail(r,"NotImplementedError","geometry query is not implemented");return none;}
        if(id==TK_TITLE)tk_text(r,w->text,args[0]);
        else {
            const char* s;if(!c_text(r,args[0],&s))return none;
            int a=0,b=0;if(*s<'0'||*s>'9') {fail(r,"ValueError","geometry must be WIDTHxHEIGHT");return none;}
            while(*s>='0'&&*s<='9'&&a<10000)a=a*10+*s++-'0';
            if(*s++!='x') {fail(r,"ValueError","geometry must be WIDTHxHEIGHT");return none;}
            while(*s>='0'&&*s<='9'&&b<10000)b=b*10+*s++-'0';
            if(*s || a<64 || b<48 || a>4096 || b>4096) {fail(r,"ValueError","geometry must be WIDTHxHEIGHT within 64x48..4096x4096");return none;}
            a=tk_min(a+16,t->screen_w);b=tk_min(b+32,t->screen_h);
            t->scene.window=(struct PyTkRect){(t->screen_w-a)/2,(t->screen_h-b)/2,a,b};
        }
    } else if(id==TK_GET || id==TK_CGET || id==TK_SET) {
        if(!argc_check(r,count,id==TK_GET?0:1,id==TK_GET?0:1))return none;
        if(id==TK_SET) {
            if(w->kind!=TK_VARIABLE)fail(r,"TypeError","set requires StringVar");else tk_text(r,w->text,args[0]);
        } else if(id==TK_GET) {
            if(w->kind!=TK_ENTRY && w->kind!=TK_VARIABLE) {fail(r,"TypeError","get requires Entry or StringVar");return none;}
            const char* text=tk_content(t,w);return string(r,text,py_length(text));
        } else {
            const char* key;if(!c_text(r,args[0],&key))return none;
            if(tk_eq(key,"text")) {const char* text=tk_content(t,w);return string(r,text,py_length(text));}
            if(tk_eq(key,"state"))return string(r,w->disabled?"disabled":"normal",w->disabled?8:6);
            fail(r,"NotImplementedError","unsupported cget option");
        }
    } else if(id==TK_INSERT || id==TK_DELETE) {
        if(w->kind!=TK_ENTRY || !argc_check(r,count,id==TK_INSERT?2:1,2)) {fail(r,"TypeError","edit requires Entry");return none;}
        int len=(int)py_length(tk_content(t,w));int positions[2]={0,0};
        unsigned n=id==TK_INSERT?1:count;
        for(unsigned i=0;i<n && !r->failed;i++) {
            if(args[i].type==V_STRING && tk_eq(args[i].object->text,"end"))positions[i]=len;
            else positions[i]=tk_min(len,tk_number(r,args[i],PY_INT_MAX));
        }
        if(r->failed)return none;
        const char* s="";
        if(id==TK_INSERT && !c_text(r,args[1],&s))return none;
        if(w->disabled)return none;
        if(id==TK_INSERT && len+py_length(s)>=PY_TK_TEXT){fail(r,"ValueError","Entry text exceeds 1023 bytes");return none;}
        tk_edit(t,index,positions[0],id==TK_INSERT?positions[0]:count==2?positions[1]:positions[0]+1,s);
    } else if(id==TK_AFTER) {
        if(!argc_check(r,count,2,2))return none;
        int ms=tk_number(r,args[0],PY_INT_MAX);
        if(!tk_callable(args[1])) {fail(r,"TypeError","after requires a callable");return none;}
        t->now=r->host->services->gui->milliseconds(r->host->context,t->session);
        for(unsigned i=0;i<32;i++)if(!t->timers[i].id) {
            if(t->next_timer==(unsigned)PY_INT_MAX){fail(r,"OverflowError","Tk timer ID exhausted");return none;}
            unsigned next=++t->next_timer;t->timers[i]=(struct TkTimer){t->now+(unsigned)ms,next,args[1]};return integer((int)next);
        }
        fail(r,"RuntimeError","Tk supports 32 pending timers");
    } else if(id==TK_CANCEL) {
        if(!argc_check(r,count,1,1))return none;
        int timer=tk_number(r,args[0],PY_INT_MAX);
        for(unsigned i=0;i<32;i++)if(t->timers[i].id==(unsigned)timer)t->timers[i].id=0;
    } else if(id==TK_PROTOCOL) {
        if(!argc_check(r,count,2,2))return none;
        const char* s;if(!c_text(r,args[0],&s))return none;
        if(!tk_eq(s,"WM_DELETE_WINDOW") || !tk_callable(args[1]))fail(r,"NotImplementedError","only WM_DELETE_WINDOW callback is supported");else t->close_command=args[1];
    } else {
        if(!argc_check(r,count,0,0))return none;
        if(id==TK_DESTROY)tk_destroy(r,index);
        else if(id==TK_QUIT)t->quit=1;
        else if(id==TK_FORGET)w->layout=0;
        else if(id==TK_FOCUS)t->focused=index;
        else if(id==TK_INVOKE) {if(w->kind!=TK_BUTTON)fail(r,"TypeError","invoke requires Button");else if(!w->disabled)return tk_callback(r,w->command);}
        else if(id==TK_LOOP || id==TK_UPDATE) {
            if(t->busy){fail(r,"RuntimeError","nested Tk event loops are not supported");return none;}
            t->busy=1;if(id==TK_LOOP)t->quit=0;
            do {if(!py_tick(r) || !tk_pump(r))break;} while(id==TK_LOOP && !t->quit);
            t->busy=0;
        }
    }
    t->dirty=1;return none;
}
static void init_tk(Runtime* r) {
    Value module=module_new(r,"_tkinter",0);
    static const char* names[]={"Tk","Frame","Label","Button","Entry","StringVar"};
    for(unsigned i=0;i<6;i++)module_function(r,module,names[i],TK_NEW+(int)i);
}
