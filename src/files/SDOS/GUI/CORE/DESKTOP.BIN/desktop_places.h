/* Where the icons are. The desktop is a grid; an icon that was moved keeps its page, column and row
   in DESKTOP_PLACES, a line "PAGE COLUMN ROW PATH" for each. The others fill the free cells in order.
   With free icon movement the line of a moved icon is "@ PAGE COLUMN ROW X Y PATH": it is X, Y from the
   corner of the screen (in units of the screen's scale), and its cell stays empty. */
#define DESKTOP_PLACES SDOS_USER_SETTINGS "/DESKTOP.ICONS"
#define PLACES_MAX 1024
struct DesktopPlace {char path[512];int page,column,row,free,x,y;};
static struct DesktopPlace* places;
static int place_count,place_room;
static int grid_columns=1,grid_rows=1,grid_pages=1;
static int icon_drag=-1,icon_x,icon_y,icon_moved;         /* the icon under the pressed button */

static struct DesktopPlace* place_find(const char* path){for(int i=0;i<place_count;i++)if(desk_equal(places[i].path,path))return &places[i];return 0;}
static struct DesktopPlace* place_make(const struct KernelApi* a,const char* path){
    struct DesktopPlace* p=place_find(path);if(p)return p;
    if(place_count==PLACES_MAX)return 0;
    if(place_count==place_room){
        int next=place_room?place_room*2:32;struct DesktopPlace* list=a->mem_alloc((usize)next*sizeof(*list));if(!list)return 0;
        for(int i=0;i<place_count;i++)list[i]=places[i];
        if(places)a->mem_free(places);
        places=list;place_room=next;
    }
    p=&places[place_count++];desk_copy(p->path,path,sizeof(p->path));p->page=p->column=p->row=p->free=p->x=p->y=0;return p;
}
static const char* place_number(const char* s,int* out){
    int v=0,n=0;while(*s==' ')s++;
    for(;*s>='0'&&*s<='9';s++,n++)if(v<100000)v=v*10+(*s-'0');
    if(!n||*s!=' ')return 0;
    *out=v;return s+1;
}
static void places_load(const struct KernelApi* a){
    usize size=0,got=0;if(!a->fs_is_file(DESKTOP_PLACES)||a->fs_get_file_size(DESKTOP_PLACES,&size)||size>1024*1024)return;
    char* text=a->mem_alloc(size+1);if(!text)return;
    if(!a->fs_read_file(DESKTOP_PLACES,text,size,&got)&&got==size){
        text[size]=0;
        for(char* s=text;*s;){
            char* line=s;while(*s&&*s!='\n')s++;
            if(*s)*s++=0;
            int page,column,row,x=0,y=0,free=*line=='@';const char* path=place_number(line+free,&page);
            if(path)path=place_number(path,&column);
            if(path)path=place_number(path,&row);
            if(path&&free)path=place_number(path,&x);
            if(path&&free)path=place_number(path,&y);
            if(!path||!*path||page>999||column>999||row>999)continue;
            char name[512];desk_copy(name,path,sizeof(name));
            for(char* c=name;*c;c++)if(*c=='\t')*c='\n';           /* between an app and its icon */
            struct DesktopPlace* p=place_make(a,name);if(p){p->page=page;p->column=column;p->row=row;p->free=free;p->x=x;p->y=y;}
        }
    }
    a->mem_free(text);
}
static int places_save(const struct KernelApi* a){
    char* text=a->mem_alloc((usize)place_count*600+1);if(!text)return -1;
    usize n=0;
    for(int i=0;i<place_count;i++){
        int v[5]={places[i].page,places[i].column,places[i].row,places[i].x,places[i].y};
        if(places[i].free){text[n++]='@';text[n++]=' ';}
        for(int j=0;j<(places[i].free?5:3);j++){char t[12];int k=0;do t[k++]=(char)('0'+v[j]%10);while(v[j]/=10);while(k)text[n++]=t[--k];text[n++]=' ';}
        for(const char* s=places[i].path;*s;s++)text[n++]=*s=='\n'?'\t':*s;
        text[n++]='\n';
    }
    sdos_ensure_home(a);int rc=a->fs_write_file(DESKTOP_PLACES,text,n);a->mem_free(text);return rc;
}
static int icon_at(int cell){for(int i=0;i<desktop_count;i++)if(desktop_files[i].cell==cell)return i;return -1;}
/* Gives each icon a cell: page*size+row*columns+column. A saved place that is taken or does not
   exist on this screen is not used now, but it is kept for a larger one. */
static void places_layout(int columns,int rows){
    int size=columns*rows,next=0;grid_columns=columns;grid_rows=rows;grid_pages=1;
    for(int i=0;i<desktop_count;i++){desktop_files[i].cell=-1;desktop_files[i].kept=desktop_files[i].free=0;}
    for(int i=0;i<desktop_count;i++){
        struct DesktopFile* f=&desktop_files[i];const struct DesktopPlace* p=place_find(f->path);if(!p)continue;
        f->kept=1;f->free=p->free;f->x=p->x;f->y=p->y;
        int cell=p->page*size+p->row*columns+p->column;
        if(p->column<columns&&p->row<rows&&icon_at(cell)<0){f->cell=cell;f->kept=0;}
    }
    for(int i=0;i<desktop_count;i++)if(desktop_files[i].cell<0){while(icon_at(next)>=0)next++;desktop_files[i].cell=next;}
    for(int i=0;i<desktop_count;i++)if(desktop_files[i].cell/size>=grid_pages)grid_pages=desktop_files[i].cell/size+1;
    if(desktop_page>=grid_pages)desktop_page=grid_pages-1;
}
/* Puts an icon into a cell; an icon that is there gets the old one. From then on no icon
   moves by itself. The caller saves: drawing comes first, a slow drive must not delay it. */
static int places_changed;
static void places_keep(const struct KernelApi* a){
    int size=grid_columns*grid_rows;
    for(int i=0;i<desktop_count;i++){
        const struct DesktopFile* f=&desktop_files[i];if(f->kept)continue;
        struct DesktopPlace* p=place_make(a,f->path);if(!p)continue;
        p->page=f->cell/size;p->column=f->cell%size%grid_columns;p->row=f->cell%size/grid_columns;p->free=f->free;p->x=f->x;p->y=f->y;
    }
    places_changed=1;
}
static void place_icon(const struct KernelApi* a,int index,int cell){
    int other=icon_at(cell),old=desktop_files[index].cell;
    if(cell<0||(cell==old&&!desktop_files[index].free))return;
    if(other==index)other=-1;
    if(other>=0){desktop_files[other].cell=old;desktop_files[other].kept=0;}
    desktop_files[index].cell=cell;desktop_files[index].kept=desktop_files[index].free=0;places_keep(a);
}
/* Free icon movement: anywhere on the screen. The icon keeps its cell, so no other icon moves. */
static void place_free(const struct KernelApi* a,int index,int x,int y){
    struct DesktopFile* f=&desktop_files[index];f->free=1;f->kept=0;f->x=x;f->y=y;places_keep(a);
}
static int first_free(int page){
    int size=grid_columns*grid_rows;
    for(int i=0;i<size;i++)if(icon_at(page*size+i)<0)return page*size+i;
    return -1;
}
