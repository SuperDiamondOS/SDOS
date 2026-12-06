static int pg_arguments(Runtime* r,Value* source,Node** names,unsigned count,const char* const* params,unsigned required,unsigned maximum,Value* args) {
    unsigned seen=0;
    for(unsigned i=0;i<maximum;i++)args[i]=none;
    for(unsigned i=0;i<count;i++) {
        unsigned index=i;
        if(names && names[i]) {
            index=maximum;
            for(unsigned j=0;j<maximum;j++)if(params && pg_match(names[i]->text,names[i]->length,params[j])){index=j;break;}
        }
        if(index>=maximum || (seen&(1U<<index))) {fail(r,"TypeError","unexpected/duplicate pygame argument");return 0;}
        args[index]=source[i];seen|=1U<<index;
    }
    if((seen&((1U<<required)-1U))!=((1U<<required)-1U)) {fail(r,"TypeError","missing pygame argument");return 0;}
    return 1;
}
static void pg_present(Runtime* r,struct PgRect area) {
    struct PgState* s=r->pg;struct PgSurface* surface=pg_surface(r,s->screen);if(!surface)return;
    area=pg_clip(area,(struct PgRect){0,0,surface->raster.w,surface->raster.h});
    for(int y=area.y;y<area.y+area.h;y++)for(int x=area.x;x<area.x+area.w;x++)surface->front[y*surface->raster.w+x]=surface->raster.pixels[y*surface->raster.w+x];
    struct PyGameFrame frame={s->window,surface->front,surface->raster.w,surface->raster.h,s->visible,s->fullscreen,s->caption};
    pg_host(r)->game_draw(r->host->context,s->session,&frame);
}
static Value pg_call(Runtime* r,Value f,Value* input,Node** names,unsigned count) {
    int id=f.number;
    struct PgState* state=pg_state(r);if(!state)return none;
    const struct PyGuiHost* host=pg_host(r);
    Value args[8]={0};
    const char* const* params=0;
    unsigned required=0,maximum=0;
    static const char* const mode_args[]={"size","flags","depth"};
    static const char* const rect_args[]={"surface","color","rect","width"};
    static const char* const line_args[]={"surface","color","start_pos","end_pos","width"};
    static const char* const circle_args[]={"surface","color","center","radius","width"};
    static const char* const fill_args[]={"color","rect","special_flags"};
    static const char* const blit_args[]={"source","dest","area","special_flags"};
    static const char* const font_args[]={"name","size","bold","italic"};
    static const char* const render_args[]={"text","antialias","color","background"};
    static const char* const tick_args[]={"framerate"};
    if(id==P_GET_RECT) {
        struct PgSurface* s=pg_surface(r,(Value){V_PG_SURFACE,0,f.object,0});if(!s)return none;
        Value rect=pg_rect_value(r,(struct PgRect){0,0,s->raster.w,s->raster.h});
        for(unsigned i=0;i<count && !r->failed;i++) {
            if(!names[i]){fail(r,"TypeError","get_rect takes Rect keyword attributes");break;}
            pg_setattr(r,rect,names[i]->text,names[i]->length,input[i]);
        }
        return rect;
    }
    if(id==P_EVENT) {
        if(!count || (names && names[0])){fail(r,"TypeError","Event needs a positional type");return none;}
        struct PgEvent e={.type=pg_int(r,input[0],0,65535)};
        for(unsigned i=1;i<count && !r->failed;i++) {
            if(!names[i]){fail(r,"TypeError","Event fields must be keywords");break;}
            Node* n=names[i];
            if(pg_match(n->text,n->length,"key"))e.key=pg_int(r,input[i],0,PY_INT_MAX);
            else if(pg_match(n->text,n->length,"button"))e.button=pg_int(r,input[i],1,3);
            else if(pg_match(n->text,n->length,"pos")){int p[2];if(pg_pair(r,input[i],p)){e.x=p[0];e.y=p[1];}}
            else fail(r,"NotImplementedError","unsupported Event field");
        }
        return r->failed?none:pg_event_value(r,e);
    }
    if(id==P_RECT) {
        for(unsigned i=0;i<count;i++)if(names[i]){fail(r,"TypeError","Rect uses positional arguments");return none;}
        struct PgRect b={0};
        if(count==1)pg_bounds(r,input[0],&b);
        else if(count==2) {int pos[2],size[2];if(pg_pair(r,input[0],pos)&&pg_pair(r,input[1],size))b=(struct PgRect){pos[0],pos[1],size[0],size[1]};}
        else if(count==4) b=(struct PgRect){pg_int(r,input[0],-1000000,1000000),pg_int(r,input[1],-1000000,1000000),pg_int(r,input[2],0,1000000),pg_int(r,input[3],0,1000000)};
        else fail(r,"TypeError","Rect expects (x,y,w,h), a rectangle, or position and size");
        if(b.w<0||b.h<0)fail(r,"ValueError","negative Rect size is not supported");
        return r->failed?none:pg_rect_value(r,b);
    }
    switch(id) {
        case P_SET_MODE:case P_SURFACE:params=mode_args;required=1;maximum=3;break;
        case P_DRAW_RECT:params=rect_args;required=3;maximum=4;break;
        case P_DRAW_LINE:params=line_args;required=4;maximum=5;break;
        case P_DRAW_CIRCLE:params=circle_args;required=4;maximum=5;break;
        case P_FILL:params=fill_args;required=1;maximum=3;break;
        case P_BLIT:params=blit_args;required=2;maximum=4;break;
        case P_FONT:params=font_args;required=2;maximum=2;break;
        case P_SYSFONT:params=font_args;required=2;maximum=4;break;
        case P_RENDER:params=render_args;required=3;maximum=4;break;
        case P_TICK:params=tick_args;maximum=1;break;
        case P_SET_AT:required=maximum=2;break;
        case P_COLLIDEPOINT:case P_RECT_MOVE:case P_RECT_MOVE_IP:required=1;maximum=2;break;
        case P_GET_AT:case P_COLORKEY:case P_COLLIDERECT:case P_CLAMP_IP:case P_CAPTION:case P_WAIT:case P_POST:required=maximum=1;break;
        case P_MOUSE_VISIBLE:case P_UPDATE:maximum=1;break;
        default:break;
    }
    if(id==P_UNSUPPORTED){fail(r,"NotImplementedError","pygame feature unavailable: no image/mixer support yet");return none;}
    if(!pg_arguments(r,input,names,count,params,required,maximum,args))return none;
    if(id==P_INIT || id==P_FONT_INIT) {
        if(!host || !host->open || !host->close || !host->poll || !host->milliseconds || !host->game_draw){fail(r,"RuntimeError","pygame display backend unavailable");return none;}
        pg_now(r);int result[2]={2,0};return id==P_INIT?pg_tuple(r,result,2):none;
    }
    if(id==P_QUIT){py_pg_close(r);state->started=0;return none;}
    if(id==P_GET_INIT)return boolean(state->started);
    if(id==P_CAPTION) {
        const char* text;if(!c_text(r,args[0],&text))return none;
        unsigned n=py_length(text);if(n>=sizeof(state->caption)){fail(r,"ValueError","caption exceeds 255 bytes");return none;}
        for(unsigned i=0;i<=n;i++)state->caption[i]=text[i];
        return none;
    }
    if(id==P_SET_MODE || id==P_SURFACE) {
        int pair[2];if(!pg_pair(r,args[0],pair))return none;
        if(pair[0]<1 || pair[1]<1 || pair[0]>2048 || pair[1]>2048){fail(r,"ValueError","surface dimensions must be 1..2048");return none;}
        int flags=args[1].type==V_NONE?0:pg_int(r,args[1],PY_INT_MIN,PY_INT_MAX);
        int depth=args[2].type==V_NONE?0:pg_int(r,args[2],0,32);
        if((flags && (id==P_SURFACE || flags!=PY_INT_MIN)) || (depth && depth!=8)){fail(r,"NotImplementedError","only software 8-bit surfaces and optional FULLSCREEN are supported");return none;}
        if(r->failed)return none;
        if(id==P_SURFACE)return pg_new_surface(r,pair[0],pair[1],0);
        if(!host || !host->open || !host->close || !host->poll || !host->game_draw || !host->milliseconds){fail(r,"RuntimeError","pygame display backend unavailable");return none;}
        Value screen=pg_new_surface(r,pair[0],pair[1],1);if(r->failed)return none;
        if(!state->session && (host->open(r->host->context,&state->session,&state->sw,&state->sh) || !state->session)) {
            pg_release_surface(r,(struct PgSurface*)screen.object->native);fail(r,"RuntimeError","cannot open pygame display (another GUI may own it)");return none;
        }
        if(state->sw<80 || state->sh<80){fail(r,"RuntimeError","pygame display too small");return none;}
        if(state->screen.type==V_PG_SURFACE) {
            Object* original=state->screen.object;pg_release_surface(r,(struct PgSurface*)original->native);
            original->native=screen.object->native;screen.object=original;
        }
        state->screen=screen;state->fullscreen=flags==PY_INT_MIN;state->quit_sent=state->dragging=0;
        if(!state->raw_keys && host->key_capture && host->key_event && host->key_state) {
            if(host->key_capture(r->host->context,1)){fail(r,"RuntimeError","keyboard already captured");return none;}
            state->raw_keys=1;
        }
        state->head=state->count=0;state->raw_x=state->raw_y=-1;state->buttons=0;
        int w=state->fullscreen?state->sw:tk_min(pair[0]+4,state->sw),h=state->fullscreen?state->sh:tk_min(pair[1]+18,state->sh);
        state->window=(struct PyTkRect){(state->sw-w)/2,(state->sh-h)/2,w,h};
        pg_now(r);pg_present(r,(struct PgRect){0,0,pair[0],pair[1]});return screen;
    }
    if(id==P_GET_SURFACE)return state->screen;
    if(id==P_KEYS || id==P_MODS) {
        if(!pg_ready(r))return none;
        if(!state->raw_keys){fail(r,"NotImplementedError","raw keyboard backend unavailable");return none;}
        pg_pump(r);if(r->failed)return none;
        if(id==P_MODS)return integer((int)state->modifiers);
        if(state->keys_snapshot.type==V_PG_KEYS) {
            const unsigned char* old=state->keys_snapshot.object->native;unsigned i=0;
            while(i<SD_KEY_COUNT && old[i]==state->held[i])i++;
            if(i==SD_KEY_COUNT)return state->keys_snapshot;
        }
        Value v=object(r,V_PG_KEYS);if(r->failed)return none;
        unsigned char* keys=py_alloc(r,SD_KEY_COUNT);if(!keys)return none;
        for(unsigned i=0;i<SD_KEY_COUNT;i++)keys[i]=state->held[i];
        v.object->native=keys;v.object->length=SD_KEY_COUNT;state->keys_snapshot=v;return v;
    }
    if(id==P_FLIP || id==P_UPDATE) {
        if(!pg_ready(r))return none;
        struct PgSurface* s=pg_surface(r,state->screen);if(!s)return none;
        if(id==P_FLIP || !count)pg_present(r,(struct PgRect){0,0,s->raster.w,s->raster.h});
        else if(args[0].type!=V_NONE){struct PgRect area;if(pg_bounds(r,args[0],&area))pg_present(r,area);}
        return none;
    }
    if(id==P_EVENTS || id==P_PUMP || id==P_POLL || id==P_POST || id==P_MOUSE_POS || id==P_MOUSE_BUTTONS || id==P_MOUSE_VISIBLE) {
        if(!pg_ready(r))return none;
        if(id==P_POST) {
            if(args[0].type!=V_PG_EVENT){fail(r,"TypeError","post requires an Event");return none;}
            pg_enqueue(state,*(struct PgEvent*)args[0].object->native);return boolean(1);
        }
        if(id==P_MOUSE_VISIBLE){int old=state->visible;if(count)state->visible=truth(args[0]);return boolean(old);}
        if(id!=P_MOUSE_POS && id!=P_MOUSE_BUTTONS)pg_pump(r);
        if(r->failed)return none;
        if(id==P_MOUSE_POS){int p[2]={state->mouse_x,state->mouse_y};return pg_tuple(r,p,2);}
        if(id==P_MOUSE_BUTTONS){int p[3]={!!(state->buttons&1),!!(state->buttons&4),!!(state->buttons&2)};return pg_tuple(r,p,3);}
        if(id==P_PUMP)return none;
        if(id==P_POLL){struct PgEvent e={0};if(state->count){e=state->events[state->head];state->head=(state->head+1)%64;state->count--;}return pg_event_value(r,e);}
        Value list=object(r,V_LIST);
        while(state->count && !r->failed){Value e=pg_event_value(r,state->events[state->head]);state->head=(state->head+1)%64;state->count--;if(!r->failed)append(r,list.object,e);}
        return list;
    }
    if(id==P_CLOCK){Value clock=object(r,V_PG_CLOCK);unsigned now=pg_now(r);if(clock.object)clock.object->length=now;return clock;}
    if(id==P_TICKS)return integer((int)(pg_now(r)&0x7FFFFFFFU));
    if(id==P_GET_TIME)return integer(f.object->stop);
    if(id==P_GET_FPS)return floating(f.object->stop?pf_div(pf_int(1000),pf_int(f.object->stop)):pf_int(0));
    if(id==P_TICK || id==P_WAIT) {
        unsigned start=pg_now(r),previous=id==P_TICK?f.object->length:start;
        int limit=id==P_WAIT?pg_int(r,args[0],0,60000):args[0].type==V_NONE?0:pg_int(r,args[0],0,1000);
        unsigned delay=id==P_WAIT?(unsigned)limit:limit?(1000U+(unsigned)limit-1)/(unsigned)limit:0;
        unsigned now=start;
        while(!r->failed && now-previous<delay && py_tick(r)) {
            if(state->session)pg_pump(r);else if(services(r)&&services(r)->poll)services(r)->poll(r->host->context);
            now=pg_now(r);
        }
        unsigned elapsed=now-previous;if(elapsed>(unsigned)PY_INT_MAX)elapsed=PY_INT_MAX;
        if(id==P_TICK){f.object->length=now;f.object->stop=(int)elapsed;}
        return integer((int)elapsed);
    }
    if(id==P_FONT || id==P_SYSFONT) {
        if(id==P_FONT && args[0].type!=V_NONE){fail(r,"NotImplementedError","Font currently supports only the built-in font: Font(None, size)");return none;}
        if(id==P_SYSFONT && ((args[2].type!=V_NONE&&truth(args[2])) || (args[3].type!=V_NONE&&truth(args[3])))){fail(r,"NotImplementedError","bold/italic fonts are not supported");return none;}
        int size=pg_int(r,args[1],1,64);Value font=object(r,V_PG_FONT);
        if(font.object)font.object->start=tk_max(1,(size+7)/8);
        return font;
    }
    if(id==P_RENDER) {
        const char* text;if(!c_text(r,args[0],&text))return none;
        unsigned length=py_length(text);if(length>256){fail(r,"ValueError","font render limit is 256 ASCII characters");return none;}
        const unsigned char* font=host&&host->font_data?host->font_data(r->host->context):0;
        if(!font){fail(r,"RuntimeError","SDOS GUI font unavailable");return none;}
        int scale=f.object->start;unsigned char fg=pg_color(r,args[2]),bg=args[3].type==V_NONE?(fg==0?1:0):pg_color(r,args[3]);
        if(r->failed)return none;
        Value result=pg_new_surface(r,(int)(length?length:1)*8*scale,8*scale,0);if(r->failed)return none;
        struct PgSurface* s=pg_surface(r,result);
        pg_fill(&s->raster,(struct PgRect){0,0,s->raster.w,s->raster.h},bg);
        if(args[3].type==V_NONE)s->raster.key=bg;
        for(unsigned i=0;i<length;i++) {
            unsigned c=(unsigned char)text[i];if(c<32||c>126)c='?';
            for(int y=0;y<8;y++)for(int x=0;x<8;x++)if(font[c*8+(unsigned)y]&(1U<<(7-x)))pg_fill(&s->raster,(struct PgRect){((int)i*8+x)*scale,y*scale,scale,scale},fg);
        }
        return result;
    }
    if(f.object && (id==P_RECT_MOVE || id==P_RECT_MOVE_IP || id==P_COLLIDERECT || id==P_COLLIDEPOINT || id==P_CLAMP_IP || id==P_RECT_COPY)) {
        struct PgRect b=*(struct PgRect*)f.object->native;
        if(id==P_RECT_COPY)return pg_rect_value(r,b);
        if(id==P_COLLIDERECT || id==P_CLAMP_IP) {
            struct PgRect other;if(!pg_bounds(r,args[0],&other))return none;
            if(id==P_COLLIDERECT)return boolean(b.w>0&&b.h>0&&other.w>0&&other.h>0&&b.x<other.x+other.w&&b.x+b.w>other.x&&b.y<other.y+other.h&&b.y+b.h>other.y);
            b.x=b.w>=other.w?other.x+(other.w-b.w)/2:tk_max(other.x,tk_min(other.x+other.w-b.w,b.x));
            b.y=b.h>=other.h?other.y+(other.h-b.h)/2:tk_max(other.y,tk_min(other.y+other.h-b.h,b.y));
            *(struct PgRect*)f.object->native=b;return none;
        }
        int pair[2];if(count==1){if(!pg_pair(r,args[0],pair))return none;}
        else {pair[0]=pg_int(r,args[0],-1000000,1000000);pair[1]=pg_int(r,args[1],-1000000,1000000);}
        if(id==P_COLLIDEPOINT)return boolean(pair[0]>=b.x&&pair[1]>=b.y&&pair[0]<b.x+b.w&&pair[1]<b.y+b.h);
        b.x+=pair[0];b.y+=pair[1];
        if(b.x<-1000000||b.x>1000000||b.y<-1000000||b.y>1000000){fail(r,"ValueError","Rect move exceeds coordinate limits");return none;}
        if(r->failed)return none;
        if(id==P_RECT_MOVE)return pg_rect_value(r,b);
        *(struct PgRect*)f.object->native=b;return none;
    }
    int draw=id==P_DRAW_RECT||id==P_DRAW_LINE||id==P_DRAW_CIRCLE;
    struct PgSurface* s=pg_surface(r,draw?args[0]:(Value){V_PG_SURFACE,0,f.object,0});if(!s)return none;
    struct PgRect bounds={0,0,s->raster.w,s->raster.h};
    if(id==P_SIZE){int p[2]={s->raster.w,s->raster.h};return pg_tuple(r,p,2);}
    if(id==P_WIDTH)return integer(s->raster.w);
    if(id==P_HEIGHT)return integer(s->raster.h);
    if(id==P_COPY || id==P_CONVERT) {
        Value copy=pg_new_surface(r,s->raster.w,s->raster.h,0);if(r->failed)return none;
        struct PgSurface* dst=pg_surface(r,copy);for(int i=0;i<s->raster.w*s->raster.h;i++)dst->raster.pixels[i]=s->raster.pixels[i];dst->raster.key=s->raster.key;return copy;
    }
    if(id==P_COLORKEY){int key=args[0].type==V_NONE?-1:pg_color(r,args[0]);if(!r->failed)s->raster.key=key;return none;}
    if(id==P_SET_AT || id==P_GET_AT) {
        int p[2];if(!pg_pair(r,args[0],p))return none;
        if(p[0]<0||p[1]<0||p[0]>=s->raster.w||p[1]>=s->raster.h){fail(r,"IndexError","pixel outside surface");return none;}
        unsigned offset=(unsigned)(p[1]*s->raster.w+p[0]);
        if(id==P_SET_AT){unsigned char color=pg_color(r,args[1]);if(!r->failed)s->raster.pixels[offset]=color;return none;}
        int rgba[4];pg_unpack(s->raster.pixels[offset],rgba);rgba[3]=255;return pg_tuple(r,rgba,4);
    }
    if(id==P_BLIT) {
        struct PgSurface* src=pg_surface(r,args[0]);int dest[2];if(!src||!pg_pair(r,args[1],dest))return none;
        struct PgRect area={0,0,src->raster.w,src->raster.h};if(args[2].type!=V_NONE && !pg_bounds(r,args[2],&area))return none;
        if(args[3].type!=V_NONE && pg_int(r,args[3],0,PY_INT_MAX)){fail(r,"NotImplementedError","blit special flags unsupported");return none;}
        if(r->failed)return none;
        return pg_rect_value(r,pg_blit(&s->raster,&src->raster,dest[0],dest[1],area));
    }
    if(id==P_FILL || id==P_DRAW_RECT) {
        unsigned char color=pg_color(r,args[id==P_FILL?0:1]);
        struct PgRect area=bounds;Value rect=args[id==P_FILL?1:2];
        if(rect.type!=V_NONE && !pg_bounds(r,rect,&area))return none;
        int width=id==P_DRAW_RECT&&args[3].type!=V_NONE?pg_int(r,args[3],0,4096):0;
        if(id==P_FILL && args[2].type!=V_NONE && pg_int(r,args[2],0,PY_INT_MAX))fail(r,"NotImplementedError","fill special flags unsupported");
        if(r->failed)return none;
        if(!width)pg_fill(&s->raster,area,color);
        else {
            width=tk_min(width,tk_min(area.w,area.h));
            pg_fill(&s->raster,(struct PgRect){area.x,area.y,area.w,width},color);
            pg_fill(&s->raster,(struct PgRect){area.x,area.y+area.h-width,area.w,width},color);
            pg_fill(&s->raster,(struct PgRect){area.x,area.y,width,area.h},color);
            pg_fill(&s->raster,(struct PgRect){area.x+area.w-width,area.y,width,area.h},color);
        }
        return pg_rect_value(r,pg_clip(area,bounds));
    }
    if(id==P_DRAW_LINE || id==P_DRAW_CIRCLE) {
        unsigned char color=pg_color(r,args[1]);int p[2];if(!pg_pair(r,args[2],p))return none;
        if(p[0]<-8192||p[0]>8192||p[1]<-8192||p[1]>8192){fail(r,"ValueError","drawing coordinate exceeds 8192");return none;}
        int width=args[4].type==V_NONE?(id==P_DRAW_LINE?1:0):pg_int(r,args[4],0,32);
        struct PgRect area={0};
        if(id==P_DRAW_LINE) {
            int end[2];if(!pg_pair(r,args[3],end))return none;
            if(end[0]<-8192||end[0]>8192||end[1]<-8192||end[1]>8192){fail(r,"ValueError","drawing coordinate exceeds 8192");return none;}
            if(!r->failed && width)pg_line(&s->raster,p[0],p[1],end[0],end[1],color,width);
            area=(struct PgRect){tk_min(p[0],end[0])-width/2,tk_min(p[1],end[1])-width/2,width?tk_max(p[0],end[0])-tk_min(p[0],end[0])+width:0,width?tk_max(p[1],end[1])-tk_min(p[1],end[1])+width:0};
        } else {
            int radius=pg_int(r,args[3],0,2048);
            if(!r->failed && radius)pg_circle(&s->raster,p[0],p[1],radius,color,width);
            area=(struct PgRect){p[0]-radius,p[1]-radius,radius?radius*2+1:0,radius?radius*2+1:0};
        }
        return r->failed?none:pg_rect_value(r,pg_clip(area,bounds));
    }
    fail(r,"NotImplementedError","pygame operation not implemented");return none;
}
