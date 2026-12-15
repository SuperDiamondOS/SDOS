/* Bounded grid subset: 16 columns, 64 placed items/rows, fixed/fr tracks,
   repeat(integer, track), repeat(auto-fill, minmax(length, fr)), row spans.
   Named lines, explicit placement, dense packing, and subgrid are unsupported. */
#define CSS_GRID_COLUMNS 16
#define CSS_GRID_ITEMS 64
struct CssGridTrack {int minimum,weight;};
static int css_grid_track(const char* value,struct CssGridTrack* track,int width) {
    *track=(struct CssGridTrack){0};
    if(ci_starts(value,"minmax(")){
        char part[96];const char* p=css_component(value+7,part,sizeof(part));
        track->minimum=css_dimension(part,0,width);if(*p!=',')return 0;
        css_component(p+1,part,sizeof(part));p=part;int n=css_number(&p);
        if(!ci_starts(p,"fr"))return 0;track->weight=gui_max_int(0,gui_min_int(10000,n));return 1;
    }
    const char* p=value;int n=css_number(&p);
    if(ci_starts(p,"fr")){track->weight=gui_max_int(0,gui_min_int(10000,n));return 1;}
    int length=browser_css_length(value,-1,width,0);if(length<0)return 0;track->minimum=length;return 1;
}
static int css_grid_tracks(const char* value,int width,int gap,int sizes[CSS_GRID_COLUMNS]) {
    struct CssGridTrack tracks[CSS_GRID_COLUMNS];int count=0;
    if(!value||ci_equal(value,"none")){sizes[0]=width;return 1;}
    if(ci_starts(value,"repeat(")){
        char repeat[48],part[128];const char* p=css_component(value+7,repeat,sizeof(repeat));if(*p!=',')return 0;
        css_component(p+1,part,sizeof(part));struct CssGridTrack t;if(!css_grid_track(part,&t,width))return 0;
        if(ci_equal(repeat,"auto-fill")||ci_equal(repeat,"auto-fit"))count=(width+gap)/gui_max_int(1,t.minimum+gap);
        else {p=repeat;count=css_number(&p)/1000;}
        count=gui_max_int(1,gui_min_int(CSS_GRID_COLUMNS,count));for(int i=0;i<count;i++)tracks[i]=t;
    }else {
        const char* p=value;char part[128];while(*p&&count<CSS_GRID_COLUMNS){p=css_next_value(p,part,sizeof(part));if(!part[0])break;
            if(!css_grid_track(part,&tracks[count],width))return 0;count++;}
    }
    if(!count)return 0;int remaining=gui_max_int(0,width-gap*(count-1)),weight=0;
    for(int i=0;i<count;i++){remaining-=tracks[i].minimum;weight+=tracks[i].weight;sizes[i]=tracks[i].minimum;}
    remaining=gui_max_int(0,remaining);int used=0,last=-1;for(int i=0;i<count;i++)if(tracks[i].weight)last=i;
    if(weight)for(int i=0;i<count;i++)if(tracks[i].weight){int share=i==last?remaining-used:css_flex_share(remaining,tracks[i].weight,weight);sizes[i]+=share;used+=share;}
    return count;
}
static void css_resize_descendants(unsigned index,int width) {
    struct CssBox* root=&css_boxes[index];struct JsBox* b=&js_boxes[root->node->js_id];b->w=gui_max_int(0,width);
    int cw=gui_max_int(0,width-root->style.padding_left-root->style.padding_right-2*root->style.border_width);
    for(unsigned j=index+1;j<css_box_count;j++)if(css_descendant(j,index)){
        struct CssBox* child=&css_boxes[j];if(child->style.position>=2||child->parent<0)continue;
        struct CssBox* parent=&css_boxes[child->parent];struct JsBox* pb=&js_boxes[parent->node->js_id];
        int available=gui_max_int(0,pb->w-2*parent->style.border_width-parent->style.padding_left-parent->style.padding_right);
        struct JsBox* cb=&js_boxes[child->node->js_id];
        if(!child->style.has_width&&(child->style.block||css_container_node(child->node,&child->style)))cb->w=gui_max_int(0,available-child->style.margin_left-child->style.margin_right);
        else if(child->style.box_width){int n=browser_css_length(child->style.box_width->text,-1,available,0);if(n>=0)cb->w=css_outer_size(&child->style,1,css_constraint(&child->style,n,1,available));}
    }
    for(int line=root->first_line;line<root->end_line&&line<(int)g_line_count;line++)if(line>=0){
        int owner=css_line_owner[line];if(owner<0||!css_descendant((unsigned)owner,index))continue;
        struct CssBox* o=&css_boxes[owner];struct JsBox* ob=&js_boxes[o->node->js_id];
        int content=gui_max_int(1,ob->w-2*o->style.border_width-o->style.padding_left-o->style.padding_right);
        g_lines[line].content_width=gui_min_int(gui_max_int(1,cw),content);
    }
}
/* Explicit line number (grid-column/grid-row/grid-area part): 0-based, or -1
   for auto/span/named lines. */
static int css_grid_line(const char* p) {
    if(!p)return -1;while(*p==' ')p++;
    if(!*p||ci_starts(p,"span")||ci_starts(p,"auto"))return -1;
    if(*p<'0'||*p>'9')return -1;
    int n=css_number(&p)/1000;return n>=1&&n<=CSS_GRID_ITEMS?n-1:-1;
}
static void css_grid_explicit(const struct BrowserStyle* c,int* row,int* col) {
    *row=*col=-1;const char* area=css_property(c,CP_GRID_AREA);
    if(area){*row=css_grid_line(area);const char* slash=area;while(*slash&&*slash!='/')slash++;if(*slash)*col=css_grid_line(slash+1);}
    const char* r=css_property(c,CP_GRID_ROW),*k=css_property(c,CP_GRID_COLUMN);
    if(r&&css_grid_line(r)>=0)*row=css_grid_line(r);
    if(k&&css_grid_line(k)>=0)*col=css_grid_line(k);
    if(*col>=CSS_GRID_COLUMNS)*col=-1;
}
static int css_grid_layout(unsigned index) {
    struct CssBox* box=&css_boxes[index];struct BrowserStyle* s=&box->style;
    const char* display=css_property(s,CP_DISPLAY);if(!display||(!ci_equal(display,"grid")&&!ci_equal(display,"inline-grid")))return 0;
    struct JsBox* outer=&js_boxes[box->node->js_id];if(!outer->layer)return 0;
    int children[CSS_GRID_ITEMS],rows[CSS_GRID_ITEMS],cols[CSS_GRID_ITEMS],spans[CSS_GRID_ITEMS],count=0;
    int erow[CSS_GRID_ITEMS],ecol[CSS_GRID_ITEMS],explicit_cols=0;
    for(unsigned j=index+1;j<css_box_count&&count<CSS_GRID_ITEMS;j++)if(css_boxes[j].parent==(int)index&&css_boxes[j].style.position<2)children[count++]=(int)j;
    for(int i=0;i<count;i++){css_grid_explicit(&css_boxes[children[i]].style,&erow[i],&ecol[i]);if(ecol[i]>=0)explicit_cols=gui_max_int(explicit_cols,ecol[i]+1);}
    /* place-items:center without tracks or explicit placement retains the
       existing single-cell overlay path. */
    if(s->center&&!css_property(s,CP_GRID_COLUMNS)&&!explicit_cols)return 0;
    if(!count)return 1;
    int horizontal=s->padding_left+s->padding_right+2*s->border_width,vertical=s->padding_top+s->padding_bottom+2*s->border_width;
    int width=gui_max_int(0,outer->w-horizontal),gap=css_dimension(css_property(s,CP_COL_GAP),0,width),row_gap=css_dimension(css_property(s,CP_ROW_GAP),0,width);
    int tracks[CSS_GRID_COLUMNS],ncols;
    /* No template but explicitly placed items: implicit auto columns sized to
       their content (e.g. a checkbox in column 1 and its text in column 2). */
    int content_tracks=!css_property(s,CP_GRID_COLUMNS)&&explicit_cols;
    if(content_tracks){ncols=explicit_cols;for(int c=0;c<ncols;c++)tracks[c]=0;}
    else ncols=css_grid_tracks(css_property(s,CP_GRID_COLUMNS),width,gap,tracks);
    if(!ncols)return 0;
    unsigned occupied[CSS_GRID_ITEMS]={0};int heights[CSS_GRID_ITEMS]={0},nrows=0,cursor=0;
    for(int i=0;i<count;i++){
        struct CssBox* child=&css_boxes[children[i]];const char* p=css_property(&child->style,CP_GRID_ROW);int span=1;
        if(p&&ci_starts(p,"span ")){p+=5;span=gui_max_int(1,gui_min_int(8,css_number(&p)/1000));}
        int row=0,col=0,found=0;
        if(ecol[i]>=0&&ecol[i]<ncols){
            col=ecol[i];row=erow[i]>=0?erow[i]:0;
            /* Explicit grid-area items may overlap (grid-area:1/1 stacking). */
            if(erow[i]<0)while(row+span<=CSS_GRID_ITEMS&&(occupied[row]&(1U<<col)))row++;
            found=row+span<=CSS_GRID_ITEMS;
        }else for(;cursor<CSS_GRID_ITEMS*ncols;cursor++){
            row=cursor/ncols;col=cursor%ncols;if(row+span>CSS_GRID_ITEMS)break;
            if(erow[i]>=0&&row!=erow[i])continue;
            found=1;for(int r=row;r<row+span;r++)if(occupied[r]&(1U<<col)){found=0;break;}
            if(found){cursor++;break;}
        }
        if(!found){count=i;break;}
        for(int r=row;r<row+span;r++)occupied[r]|=1U<<col;
        rows[i]=row;cols[i]=col;spans[i]=span;nrows=gui_max_int(nrows,row+span);
    }
    if(content_tracks)for(int i=0;i<count;i++){
        struct CssBox* child=&css_boxes[children[i]];int w;
        if(child->style.has_width)w=css_outer_size(&child->style,1,child->style.width);
        else{int budget=64;w=css_preferred_width(child->node,s,width,&budget);}
        w+=child->style.margin_left+child->style.margin_right;
        tracks[cols[i]]=gui_max_int(tracks[cols[i]],gui_min_int(width,w));
    }
    for(int i=0;i<count;i++){
        struct CssBox* child=&css_boxes[children[i]];int row=rows[i],col=cols[i],span=spans[i];
        struct JsBox* b=&js_boxes[child->node->js_id];const char* justify=css_property(s,CP_JUSTIFY_ITEMS);
        if(!justify&&s->center)justify="center";
        int target=tracks[col]-child->style.margin_left-child->style.margin_right;
        if(child->style.has_width)target=css_outer_size(&child->style,1,child->style.width);
        else if(justify&&ci_equal(justify,"center")){int budget=64;target=gui_min_int(target,css_preferred_width(child->node,s,target,&budget));}
        css_resize_descendants(children[i],gui_max_int(0,target));
        if(span==1)heights[row]=gui_max_int(heights[row],css_natural_height[children[i]]+child->style.margin_top+child->style.margin_bottom);
    }
    for(int i=0;i<count;i++)if(spans[i]>1){
        struct CssBox* c=&css_boxes[children[i]];int need=css_natural_height[children[i]]+c->style.margin_top+c->style.margin_bottom-row_gap*(spans[i]-1),used=0;
        for(int r=rows[i];r<rows[i]+spans[i];r++)used+=heights[r];
        int extra=gui_max_int(0,need-used);for(int r=0;r<spans[i];r++)heights[rows[i]+r]+=extra/spans[i]+(r<extra%spans[i]);
    }
    int height=row_gap*gui_max_int(0,nrows-1);for(int r=0;r<nrows;r++)height+=heights[r];
    int x=outer->x+s->border_width+s->padding_left,y=outer->y+s->border_width+s->padding_top;
    for(int i=0;i<count;i++){
        struct CssBox* child=&css_boxes[children[i]];struct JsBox* b=&js_boxes[child->node->js_id];int px=x,py=y,area=0;
        for(int c=0;c<cols[i];c++)px+=tracks[c]+gap;for(int r=0;r<rows[i];r++)py+=heights[r]+row_gap;
        for(int r=0;r<spans[i];r++)area+=heights[rows[i]+r];area+=row_gap*(spans[i]-1);
        const char* justify=css_property(s,CP_JUSTIFY_ITEMS),*align=css_property(s,CP_ALIGN);
        if(s->center){if(!justify)justify="center";if(!align)align="center";}
        if(justify&&ci_equal(justify,"center"))px+=gui_max_int(0,(tracks[cols[i]]-b->w)/2);
        if(!child->style.has_height&&(!align||ci_equal(align,"stretch")))b->h=gui_max_int(0,area-child->style.margin_top-child->style.margin_bottom);
        else if(align&&ci_equal(align,"center"))py+=gui_max_int(0,(area-b->h)/2);
        css_move_subtree(children[i],px+child->style.margin_left-b->x,py+child->style.margin_top-b->y);
    }
    if(!s->has_height)outer->h=css_outer_size(s,0,css_constraint(s,height+(s->border_box?vertical:0),0,g_css_view_height));
    return 1;
}
