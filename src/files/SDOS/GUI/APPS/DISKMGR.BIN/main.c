#include "gui_common.h"
#include "disk_model.h"

static struct DiskManager manager;
static void text(struct GuiCanvas* c,int x,int y,int cols,u8 color,const char* value){
    char line[128];if(cols<1)return;if(cols>127)cols=127;
    diskui_copy(line,value,(usize)cols+1);gui_draw_text(c,x,y,color,line);
}
static void button(struct GuiCanvas* c,int x,int y,int w,const char* label,int active){
    gui_fill_rect(c,x,y,w,16,active?34:60);text(c,x+4,y+4,(w-8)/8,231,label);
}
static void field(struct GuiCanvas* c,int x,int y,int cols,const char* label,const char* value){
    char line[160];diskui_copy(line,label,sizeof(line));usize n=0;while(line[n])n++;
    diskui_copy(line+n,value,sizeof(line)-n);text(c,x,y,cols,231,line);
}
static void row_title(const struct StorageRequest* r,u32 kind,char out[128]){
    char n[24];u32 id=kind==STORAGE_DISKS?r->info.disk.id:kind==STORAGE_PARTITIONS?r->info.partition.id:r->info.volume.id;
    diskui_number(n,id);diskui_copy(out,n,128);usize at=0;while(out[at])at++;
    out[at++]=' ';out[at++]=' ';out[at]=0;
    const char* name=kind==STORAGE_DISKS?r->info.disk.name:kind==STORAGE_PARTITIONS?r->info.partition.label:r->info.volume.label;
    usize cap=kind==STORAGE_DISKS?sizeof(r->info.disk.name):80;
    if(!*name)name=kind==STORAGE_PARTITIONS?"(partition)":"(unlabelled)";
    diskui_copy(out+at,name,cap);
}
static int split_width(int w){return w>=480?132:96;}
#define DISK_ROW_HEIGHT 84
static struct DiskLayout row_layout;
static int disk_rows(int h){int n=(h-142)/DISK_ROW_HEIGHT;return n>0?n:1;}
static int extent_hit(const struct DiskLayout* l,unsigned long long sectors,int width,int px){
    if(px<0||px>=width||!sectors||l->loading||l->status)return -1;
    for(u32 i=0;i<l->extent_count;i++){
        int a=(int)disklayout_pixel(l->extents[i].first,sectors,(u32)width);
        int b=(int)disklayout_pixel(l->extents[i].first+l->extents[i].sectors,sectors,(u32)width);
        if(px>=a&&px<b)return (int)i;
    }return -1;
}
static void mib(struct GuiCanvas* c,int x,int y,int cols,const char* label,unsigned long long from,unsigned long long to){
    char line[80],n[24];usize at=0;
    diskui_copy(line,label,sizeof(line));while(line[at])at++;
    diskui_number(n,from>>11);diskui_copy(line+at,n,sizeof(line)-at);while(line[at])at++;
    diskui_copy(line+at," to ",sizeof(line)-at);while(line[at])at++;
    diskui_number(n,to>>11);diskui_copy(line+at,n,sizeof(line)-at);text(c,x,y,cols,231,line);
}
static void create_dialog(struct GuiCanvas* c,int x,int y,int w,int h){
    struct DiskManager* m=&manager;if(!m->create_open)return;
    int place=m->create_open==2;
    int yy=y+(h-144)/2,cols=(w-48)/8;
    gui_fill_rect(c,x+12,yy,w-24,144,60);
    text(c,x+20,yy+8,cols,231,place?"MOVE OR RESIZE PARTITION":"CREATE PARTITION");
    if(place)mib(c,x+20,yy+27,cols,"Room in MiB: from ",m->room_from,m->room_to);
    else text(c,x+20,yy+27,cols,231,"Choose an inclusive sector range.");
    text(c,x+20,yy+49,6,231,"Start:");
    gui_fill_rect(c,x+76,yy+44,w-100,18,m->editing==2?34:232);
    text(c,x+80,yy+49,(w-108)/8,231,m->layout.first);
    text(c,x+20,yy+73,6,231,place?"Size:":"End:");
    gui_fill_rect(c,x+76,yy+68,w-100,18,m->editing==3?34:232);
    text(c,x+80,yy+73,(w-108)/8,231,m->layout.last);
    unsigned long long first,last;char size[32];
    if(place){
        if(!diskmgr_place_range(m,&first,&last))mib(c,x+20,yy+94,cols,"From MiB ",first,first+last);
        else text(c,x+20,yy+94,cols,229,"Another start or size that fits there.");
    }else if(!disklayout_range(&m->layout,&first,&last)){
        diskui_capacity(size,last-first+1,1);field(c,x+20,yy+94,cols,"Size: ",size);
    }else text(c,x+20,yy+94,cols,229,"Range must stay in unallocated space.");
    button(c,x+20,yy+116,112,place?"Continue...":"Create...",1);
    button(c,x+w-116,yy+116,92,"Cancel",0);
}
/* The menu of what is selected on the disk strip. */
enum MenuEntry {MENU_CREATE,MENU_PLACE,MENU_FORMAT,MENU_DELETE,MENU_GPT,MENU_MBR,MENU_ENTRIES};
static const char* const menu_names[MENU_ENTRIES]={"Create partition","Move or resize...","Format...","Delete...","New GPT table...","New MBR table..."};
#define MENU_MOST 5
static int menu_entries(int out[MENU_MOST]){
    int n=0;
    if(diskmgr_partition(&manager)){out[n++]=MENU_PLACE;out[n++]=MENU_FORMAT;out[n++]=MENU_DELETE;}else if(manager.layout.extent_count)out[n++]=MENU_CREATE;
    out[n++]=MENU_GPT;out[n++]=MENU_MBR;return n;
}
#define MENU_ROW 20
static void open_menu(int px,int py,int x,int y,int w,int h){
    int list[MENU_MOST],n=menu_entries(list);struct DiskManager* m=&manager;
    m->menu_x=gui_min_int(px,x+w-168);if(m->menu_x<x+8)m->menu_x=x+8;
    m->menu_y=gui_min_int(py,y+h-6-n*MENU_ROW);if(m->menu_y<y+16)m->menu_y=y+16;
    m->menu_open=1;m->menu_at=0;
}
static void erase_confirmation(struct GuiCanvas* c,int x,int y,int w,int h){
    struct DiskManager* m=&manager;int yy=y+(h-144)/2,cols=(w-32)/8,whole=m->confirm_operation==STORAGE_DISK_TABLE;char n[32];
    gui_fill_rect(c,x+6,yy-2,w-12,148,196);gui_fill_rect(c,x+8,yy,w-16,144,52);
    text(c,x+16,yy+8,cols,226,whole?"EVERYTHING ON THIS DISK WILL BE ERASED":"EVERYTHING ON THIS PARTITION WILL BE ERASED");
    const struct StorageDiskInfo* d=&m->rows[m->selected].info.disk;
    field(c,x+16,yy+28,cols,"Disk: ",d->name);
    diskui_capacity(n,whole?d->sectors:m->confirm_last-m->confirm_first+1,1);field(c,x+16,yy+42,cols,"Size: ",n);
    if(whole){
        diskui_number(n,m->layout.count);field(c,x+16,yy+56,cols,"Partitions that are lost: ",n);
        field(c,x+16,yy+74,cols,"Then it is empty, with a table of this kind: ",m->confirm_table);
    }else if(m->confirm_operation==STORAGE_PARTITION_FORMAT){
        text(c,x+16,yy+74,7,231,"Name:");gui_fill_rect(c,x+64,yy+68,112,18,232);text(c,x+68,yy+73,12,231,m->confirm_label);
        text(c,x+184,yy+73,(w-200)/8,231,"The new filesystem is FAT32.");
    }else text(c,x+16,yy+74,cols,231,"The partition is removed.");
    text(c,x+16,yy+98,cols,229,"There is no way back.");
    button(c,x+16,yy+118,112,"Erase  Enter",1);button(c,x+w-120,yy+118,96,"Cancel Esc",0);
}
static int center(int x,int w,const char* s,int size){int n=0;while(s[n])n++;return x+(w-n*size)/2;}
/* Over the whole window: nobody should miss it. */
static void place_confirmation(struct GuiCanvas* c,int x,int y,int w,int h){
    struct DiskManager* m=&manager;int cols=(w-32)/8,size=w>=480?16:8,yy=y+30+(h-264)/3;
    const struct StoragePartitionInfo* p=diskmgr_partition(m);
    gui_fill_rect(c,x+4,y+18,w-8,h-22,196);gui_fill_rect(c,x+10,y+24,w-20,h-34,52);
    gui_draw_text_px(c,center(x,w,"WARNING!",size*2),yy,226,"WARNING!",size*2);yy+=size*2+12;
    static const char* const big[]={"A POWER CUT CAN DESTROY","EVERYTHING ON THIS PARTITION"};
    for(int i=0;i<2;i++){gui_draw_text_px(c,center(x,w,big[i],size),yy,231,big[i],size);yy+=size+6;}
    yy+=8;text(c,x+16,yy,cols,231,"Make a backup of it first.");
    text(c,x+16,yy+14,cols,231,"Laptops: connect the charger.");
    text(c,x+16,yy+28,cols,231,"It can take hours without a stop.");
    if(p)mib(c,x+16,yy+50,cols,"Now:  from MiB ",p->first_sector,p->first_sector+p->sectors);
    mib(c,x+16,yy+64,cols,"Then: from MiB ",m->confirm_first,m->confirm_last+1);
    button(c,x+16,y+h-34,136,"Change it  Enter",1);button(c,x+w-120,y+h-34,96,"Cancel Esc",0);
}
static void draw_moving(struct GuiCanvas* c,int x,int y,int w,int h){
    struct DiskManager* m=&manager;int yy=y+(h-120)/2,cols=(w-32)/8;char n[24];u32 percent=m->job.now.index>100?100:m->job.now.index;
    gui_fill_rect(c,x+4,y+18,w-8,h-22,52);
    text(c,x+16,yy,cols,226,"DO NOT SWITCH OFF THE COMPUTER");text(c,x+16,yy+14,cols,231,"Without power the data is lost.");
    text(c,x+16,yy+44,cols-6,231,m->job.now.info.partition.label);diskui_number(n,percent);usize at=0;while(n[at])at++;
    n[at]='%';n[at+1]=0;text(c,x+w-48,yy+44,5,231,n);
    gui_fill_rect(c,x+16,yy+60,w-32,18,16);gui_fill_rect(c,x+18,yy+62,(int)((u32)(w-36)*percent/100U),14,34);
}
static void confirmation(struct GuiCanvas* c,int x,int y,int w,int h){
    if(manager.confirm_operation==STORAGE_PARTITION_PLACE){place_confirmation(c,x,y,w,h);return;}
    if(manager.confirm_operation==STORAGE_DISK_TABLE||manager.confirm_operation==STORAGE_PARTITION_FORMAT||manager.confirm_operation==STORAGE_PARTITION_DELETE){
        erase_confirmation(c,x,y,w,h);return;
    }
    struct DiskManager* m=&manager;if(!m->confirm_operation)return;
    int yy=y+(h-144)/2,cols=(w-32)/8;char n[24];
    gui_fill_rect(c,x+8,yy,w-16,144,52);
    text(c,x+16,yy+8,cols,231,"CONFIRM PERSISTENT DISK CHANGE");
    diskui_number(n,m->confirm_id);
    field(c,x+16,yy+28,cols,m->confirm_operation==STORAGE_PARTITION_CREATE?"Disk ID: ":"Volume ID: ",n);
    if(m->confirm_operation==STORAGE_PARTITION_CREATE){
        diskui_number(n,m->confirm_first);field(c,x+16,yy+44,cols,"Start LBA: ",n);
        diskui_number(n,m->confirm_last);field(c,x+16,yy+60,cols,"End LBA (inclusive): ",n);
        text(c,x+16,yy+80,cols,231,"Adds a partition. It is not formatted.");
    }else{
        field(c,x+16,yy+44,cols,"New FAT32 label: ",m->confirm_label);
        text(c,x+16,yy+64,cols,231,"Writes the volume label to disk.");
    }
    text(c,x+16,yy+98,cols,229,"Power loss can damage disk metadata.");
    button(c,x+16,yy+118,112,"Confirm Enter",1);
    button(c,x+w-120,yy+118,96,"Cancel Esc",0);
}
static void draw_partitions(struct GuiCanvas* c,int x,int y,int w,int h,int top,int visible){
    struct DiskManager* m=&manager;struct DiskLayout* l=&m->layout;
    int split=split_width(w),rx=x+split+8,rw=w-split-16,cols=rw/8;
    for(int row=0;row<visible&&(u32)(row+top)<m->count;row++){
        u32 i=(u32)(row+top);int yy=y+46+row*DISK_ROW_HEIGHT;char line[128],bytes[32];
        gui_fill_rect(c,x+6,yy,split-10,74,i==m->selected?34:60);
        const struct StorageDiskInfo* d=&m->rows[i].info.disk;
        diskui_number(bytes,d->id);field(c,x+12,yy+8,(split-20)/8,"Disk ",bytes);
        text(c,x+12,yy+24,(split-20)/8,231,d->name);
        diskui_capacity(bytes,d->sectors,(d->flags&STORAGE_CAPACITY_KNOWN)!=0);
        text(c,x+12,yy+40,(split-20)/8,231,bytes);
        text(c,x+12,yy+56,(split-20)/8,229,diskui_access(d->flags));
        diskmgr_row_layout(m,i,&row_layout);
        gui_fill_rect(c,rx,yy,rw,74,16);
        if(d->flags&STORAGE_NO_MEDIA){text(c,rx+8,yy+30,cols-2,231,"No media inserted");continue;}
        if(row_layout.loading){text(c,rx+8,yy+30,cols-2,231,"Loading partitions...");continue;}
        if(row_layout.status){text(c,rx+8,yy+30,cols-2,229,diskui_error(row_layout.status));continue;}
        for(u32 j=0;j<row_layout.extent_count;j++){
            const struct DiskExtent* e=&row_layout.extents[j];
            int a=(int)disklayout_pixel(e->first,d->sectors,(u32)rw);
            int b=(int)disklayout_pixel(e->first+e->sectors,d->sectors,(u32)rw);
            int bw=b-a;if(bw<=0)continue;
            int free=e->partition==DISKMGR_FREE;
            gui_fill_rect(c,rx+a,yy,bw,74,free?16:25);
            gui_fill_rect(c,rx+a,yy,1,74,231);
            if(i==m->selected&&j==l->selected){
                gui_fill_rect(c,rx+a,yy,bw,2,231);gui_fill_rect(c,rx+a,yy+72,bw,2,231);
            }
            if(bw<24)continue;
            if(free)diskui_copy(line,"Unallocated",sizeof(line));
            else {
                const struct StoragePartitionInfo* p=&row_layout.parts[e->partition];
                if(p->label[0])diskui_copy(line,p->label,sizeof(line));
                else {diskui_copy(line,"Partition ",sizeof(line));diskui_number(bytes,p->number);diskui_copy(line+10,bytes,sizeof(line)-10);}
            }
            text(c,rx+a+5,yy+16,(bw-10)/8,231,line);
            diskui_capacity(bytes,e->sectors,1);text(c,rx+a+5,yy+34,(bw-10)/8,231,bytes);
            if(free)text(c,rx+a+5,yy+52,(bw-10)/8,229,"Right-click: create");
        }
    }
    if(!m->count){text(c,rx,y+48,cols,229,m->loading?"Loading disks...":"No disks");return;}
    if(l->extent_count&&!l->loading&&!l->status){
        const struct DiskExtent* e=&l->extents[l->selected];char size[32];
        diskui_capacity(size,e->sectors,1);
        field(c,x+8,y+h-91,(w-16)/8,e->partition==DISKMGR_FREE?"Unallocated: ":"Partition size: ",size);
        text(c,x+8,y+h-77,(w-16)/8,229,"Select a region. Right-click: create, move, resize, format, delete.");
    }
}
static void draw(struct GuiCanvas* c,int x,int y,int w,int h,int top,int visible){
    struct DiskManager* m=&manager;int cols=(w-16)/8,detail=y+h-182;
    gui_clear(c,17);gui_draw_window(c,x,y,w,h,"DISK MANAGER");
    button(c,x+w-20,y+2,16,"X",0);
    button(c,x+8,y+22,64,"Disks",m->kind==STORAGE_DISKS);
    button(c,x+76,y+22,96,"Partitions",m->kind==STORAGE_PARTITIONS);
    button(c,x+176,y+22,80,"Volumes",m->kind==STORAGE_VOLUMES);
    if(m->kind==STORAGE_PARTITIONS){draw_partitions(c,x,y,w,h,top,visible);goto footer;}
    for(int row=0;row<visible&&(u32)(row+top)<m->count;row++){
        u32 i=(u32)(row+top);const struct StorageRequest* r=&m->rows[i];int yy=y+46+row*24;
        gui_fill_rect(c,x+6,yy-2,w-12,23,i==m->selected?34:232);
        char line[128],bytes[32];row_title(r,m->kind,line);text(c,x+10,yy,cols,231,line);
        u32 flags=m->kind==STORAGE_DISKS?r->info.disk.flags:m->kind==STORAGE_PARTITIONS?r->info.partition.flags:r->info.volume.flags;
        unsigned long long sectors=m->kind==STORAGE_DISKS?r->info.disk.sectors:m->kind==STORAGE_PARTITIONS?r->info.partition.sectors:r->info.volume.sectors;
        diskui_capacity(bytes,sectors,m->kind==STORAGE_DISKS?(flags&STORAGE_CAPACITY_KNOWN)!=0:sectors!=0);
        field(c,x+10,yy+11,cols,"Extent: ",bytes);
        if(w>=440)text(c,x+w-118,yy+11,14,229,diskui_access(flags));
    }
    if(m->loading)text(c,x+8,detail-13,cols,229,"Loading...");
    else if(!m->count)text(c,x+8,y+48,cols,229,"No records");
    gui_fill_rect(c,x+8,detail-3,w-16,1,60);
    if(m->count){
        const struct StorageRequest* r=&m->rows[m->selected];char b[80],n[24];
        if(m->kind==STORAGE_DISKS){
            field(c,x+8,detail,cols,"Class: ",diskui_class(r->info.disk.disk_class));
            field(c,x+8,detail+12,cols,"Medium: ",diskui_medium(r->info.disk.medium));
            diskui_copy(b,r->info.disk.driver,sizeof(r->info.disk.driver));field(c,x+8,detail+24,cols,"Driver: ",b);
            diskui_copy(b,r->info.disk.table,sizeof(r->info.disk.table));field(c,x+8,detail+36,cols,"Partition table: ",b);
            field(c,x+8,detail+48,cols,"Access: ",diskui_access(r->info.disk.flags));
            text(c,x+8,detail+60,cols,229,"SMART: unavailable (no kernel API)");
        }else if(m->kind==STORAGE_PARTITIONS){
            const struct StoragePartitionInfo* p=&r->info.partition;
            diskui_number(n,p->disk_id);field(c,x+8,detail,cols,"Disk ID: ",n);
            diskui_number(n,p->first_sector);field(c,x+8,detail+12,cols,"First sector: ",n);
            diskui_number(n,p->sectors);field(c,x+8,detail+24,cols,"Sectors: ",n);
            diskui_copy(b,p->uuid,sizeof(p->uuid));field(c,x+8,detail+36,cols,"UUID: ",b);
            diskui_copy(b,p->type,sizeof(p->type));field(c,x+8,detail+48,cols,"Type: ",b);
            field(c,x+8,detail+60,cols,"Access: ",diskui_access(p->flags));
        }else{
            const struct StorageVolumeInfo* v=&r->info.volume;
            diskui_copy(b,v->filesystem,sizeof(v->filesystem));field(c,x+8,detail,cols,"Filesystem: ",b);
            diskui_copy(b,v->mount_path,sizeof(v->mount_path));field(c,x+8,detail+12,cols,"Mount: ",*b?b:"(unmounted)");
            if(m->space_status==STORAGE_OK){
                diskui_bytes(b,m->space.used_bytes);field(c,x+8,detail+24,cols,"Used: ",b);
                diskui_bytes(b,m->space.free_bytes);field(c,x+8,detail+36,cols,"Free: ",b);
                diskui_bytes(b,m->space.total_bytes);field(c,x+8,detail+48,cols,"Data capacity: ",b);
            }else text(c,x+8,detail+24,cols,229,!v->mount_path[0]?"Mount to query allocation counts":m->space_status==STORAGE_BUSY?"Calculating allocation counts...":diskui_error(m->space_status));
            field(c,x+8,detail+60,cols,v->flags&STORAGE_PROTECTED?"Protected / ":"Access: ",diskui_access(v->flags));
            if(!v->mount_path[0]){
                gui_fill_rect(c,x+8,detail+74,w-142,16,m->editing?34:232);
                text(c,x+12,detail+78,(w-150)/8,231,*m->mount_path?m->mount_path:"(automatic mount path)");
                button(c,x+w-128,detail+74,48,m->readonly?"RO*":"RO",m->readonly);
            }else text(c,x+8,detail+78,(w-92)/8,229,"Unmount requires confirmation");
            button(c,x+w-76,detail+74,68,v->mount_path[0]?"Unmount":"Mount",0);
            if(!v->mount_path[0]){
                gui_fill_rect(c,x+8,detail+94,w-142,16,m->editing==4?34:232);
                text(c,x+12,detail+98,(w-150)/8,231,*m->label?m->label:"New FAT32 volume label");
                button(c,x+w-128,detail+94,120,"Rename...",0);
            }
        }
    }
footer:
    text(c,x+8,y+h-47-13,cols,229,m->status?m->status:"");
    button(c,x+8,y+h-47,72,"Refresh",0);button(c,x+84,y+h-47,64,"Rescan",0);
    button(c,x+w-144,y+h-47,64,"< Prev",0);button(c,x+w-76,y+h-47,68,"Next >",0);
    text(c,x+8,y+h-22,cols,229,m->kind==STORAGE_PARTITIONS?"Arrows: select  Enter: menu  C: create":"Changes need superadmin.");
    if(m->menu_open){
        int list[MENU_MOST],n=menu_entries(list),rc=disklayout_writable(&m->layout,&m->rows[m->selected].info.disk);
        gui_fill_rect(c,m->menu_x,m->menu_y,160,n*MENU_ROW,60);
        for(int i=0;i<n;i++){
            if(i==m->menu_at)gui_fill_rect(c,m->menu_x,m->menu_y+i*MENU_ROW,160,MENU_ROW,34);
            text(c,m->menu_x+8,m->menu_y+i*MENU_ROW+6,18,rc&&list[i]<MENU_GPT?245:231,menu_names[list[i]]);
        }
    }
    create_dialog(c,x,y,w,h);
    confirmation(c,x,y,w,h);
    if(m->moving)draw_moving(c,x,y,w,h);
}
static void begin_create(void){
    struct DiskManager* m=&manager;m->menu_open=0;
    if(!m->count||!m->layout.extent_count||m->layout.selected>=m->layout.extent_count)return;
    if(m->layout.extents[m->layout.selected].partition!=DISKMGR_FREE){m->status="Select black unallocated space first.";return;}
    int rc=disklayout_writable(&m->layout,&m->rows[m->selected].info.disk);
    if(rc){m->status=diskui_error(rc);return;}
    m->create_open=1;m->editing=2;
}
/* After Create... or Continue... */
static void create_next(void){
    if(manager.create_open==2)(void)diskmgr_place_prepare(&manager);
    else if(!diskmgr_prepare(&manager,STORAGE_PARTITION_CREATE))manager.create_open=0;
}
static void menu_choose(const struct KernelApi* api,int at){
    int list[MENU_MOST],n=menu_entries(list);manager.menu_open=0;if(at<0||at>=n)return;
    if(list[at]==MENU_CREATE)begin_create();
    else if(list[at]==MENU_PLACE)(void)diskmgr_place(&manager,api);
    else if(list[at]==MENU_FORMAT)(void)diskmgr_erase(&manager,STORAGE_PARTITION_FORMAT,0);
    else if(list[at]==MENU_DELETE)(void)diskmgr_erase(&manager,STORAGE_PARTITION_DELETE,0);
    else (void)diskmgr_erase(&manager,STORAGE_DISK_TABLE,list[at]==MENU_GPT?"GPT":"MBR");
}
static int partition_pointer(int px,int py,int x,int y,int w,int h,int top,int visible,int right,u32 now){
    struct DiskManager* m=&manager;
    if(m->kind!=STORAGE_PARTITIONS||m->loading||m->create_open||m->confirm_operation||
       !gui_in_rect(px,py,x+6,y+46,w-12,visible*DISK_ROW_HEIGHT))return 0;
    int row=(py-y-46)/DISK_ROW_HEIGHT;
    if((py-y-46)%DISK_ROW_HEIGHT>=74||(u32)(row+top)>=m->count)return 0;
    u32 index=(u32)(row+top);if(index!=m->selected)diskmgr_select(m,index,now);
    int rx=x+split_width(w)+8,rw=w-split_width(w)-16;
    int hit=extent_hit(&m->layout,m->rows[index].info.disk.sectors,rw,px-rx);
    m->menu_open=0;
    if(hit>=0)disklayout_select(&m->layout,(u32)hit);
    if(right)open_menu(px,py,x,y,w,h);
    return 1;
}
void app_main(const struct KernelApi* api){
    if(!api->storage_control||!api->desktop_start||!api->read_char_nonblock||!api->mouse_get_state||!api->yield||!api->uptime_ms){
        api->print("DISKMGR: required storage/desktop APIs unavailable.\n");return;
    }
    int connected=1;for(int tries=0;tries<10000&&connected>0;tries++){connected=api->desktop_start(DESKTOP_CONNECT);if(connected>0)gui_idle(api);}
    if(connected){api->desktop_start(DESKTOP_DISCONNECT);api->print("DISKMGR: desktop unavailable.\n");return;}
    struct GuiCanvas c;int vw=GUI_DEFAULT_WIDTH,vh=GUI_DEFAULT_HEIGHT;
    gui_load_resolution(api,&vw,&vh);gui_canvas_init(&c,api,vw,vh);gui_sync_mouse_bounds(&c);
    if(!c.managed||c.view_w<304||c.view_h<264){gui_canvas_close(&c);api->desktop_start(DESKTOP_DISCONNECT);api->print("DISKMGR: requires a managed window of at least 304x264.\n");return;}
    int x=4,y=4,w=gui_min_int(c.view_w-8,624),h=gui_min_int(c.view_h-8,448);
    int visible=disk_rows(h);
    int running=1,dirty=1,top=0;u8 buttons=0;
    diskmgr_begin(&manager,STORAGE_PARTITIONS,0);
    while(running){
        u32 now=api->uptime_ms();
        if(manager.moving){                                 /* nothing else, and the window stays open */
            if(diskmgr_moving(&manager))dirty=1;
            while(api->read_char_nonblock()){}
            buttons=0xff;if(!dirty){gui_idle(api);continue;}
            dirty=0;draw(&c,x,y,w,h,top,visible);gui_present(&c);gui_idle(api);continue;
        }
        if(diskmgr_poll(&manager,api,now))dirty=1;
        struct GuiMouseInput mouse;int refresh=0,rescan=0,action=0,move=0,page=0;u32 tab=0;
        if(gui_mouse_sample(&c,api,buttons,&mouse)==0){
            if((mouse.buttons&2U)&&!(buttons&2U)){
                if(partition_pointer(mouse.view_x,mouse.view_y,x,y,w,h,top,visible,1,now))dirty=1;
            }
            if(mouse.left_pressed){
                int px=mouse.view_x,py=mouse.view_y,detail=y+h-182;
                if(manager.confirm_operation){
                    int big=manager.confirm_operation==STORAGE_PARTITION_PLACE,yy=big?y+h-34-118:y+(h-144)/2;
                    if(gui_in_rect(px,py,x+16,yy+118,big?136:112,16)){diskmgr_confirm(&manager,api);dirty=1;}
                    else if(gui_in_rect(px,py,x+w-120,yy+118,96,16)){manager.confirm_operation=manager.confirm_id=0;manager.status="Change cancelled";dirty=1;}
                }
                else if(manager.menu_open){
                    menu_choose(api,px>=manager.menu_x&&px<manager.menu_x+160&&py>=manager.menu_y?(py-manager.menu_y)/MENU_ROW:-1);dirty=1;
                }
                else if(manager.create_open){
                    int yy=y+(h-144)/2;
                    if(gui_in_rect(px,py,x+76,yy+44,w-100,18))manager.editing=2;
                    else if(gui_in_rect(px,py,x+76,yy+68,w-100,18))manager.editing=3;
                    else if(gui_in_rect(px,py,x+20,yy+116,112,16)){
                        create_next();
                    }else if(gui_in_rect(px,py,x+w-116,yy+116,92,16)){manager.create_open=0;manager.editing=0;}
                    dirty=1;
                }
                else if(gui_in_rect(px,py,x+w-20,y+2,16,16))running=0;
                else if(gui_in_rect(px,py,x+8,y+22,64,16))tab=STORAGE_DISKS;
                else if(gui_in_rect(px,py,x+76,y+22,96,16))tab=STORAGE_PARTITIONS;
                else if(gui_in_rect(px,py,x+176,y+22,80,16))tab=STORAGE_VOLUMES;
                else if(partition_pointer(px,py,x,y,w,h,top,visible,0,now))dirty=1;
                else if(manager.kind!=STORAGE_PARTITIONS&&gui_in_rect(px,py,x+6,y+44,w-12,visible*24)){diskmgr_select(&manager,(u32)(top+(py-y-44)/24),now);dirty=1;}
                else if(gui_in_rect(px,py,x+8,y+h-47,72,16))refresh=1;
                else if(gui_in_rect(px,py,x+84,y+h-47,64,16))rescan=1;
                else if(gui_in_rect(px,py,x+w-144,y+h-47,64,16))page=-1;
                else if(gui_in_rect(px,py,x+w-76,y+h-47,68,16))page=1;
                else if(manager.kind==STORAGE_VOLUMES&&manager.count){
                    int mounted=manager.rows[manager.selected].info.volume.mount_path[0]!=0;
                    if(!mounted&&gui_in_rect(px,py,x+8,detail+74,w-142,16)){manager.editing=1;dirty=1;}
                    else if(!mounted&&gui_in_rect(px,py,x+w-128,detail+74,48,16)){manager.readonly=!manager.readonly;dirty=1;}
                    else if(gui_in_rect(px,py,x+w-76,detail+74,68,16))action=1;
                    else if(!mounted&&gui_in_rect(px,py,x+8,detail+94,w-142,16)){manager.editing=4;dirty=1;}
                    else if(!mounted&&gui_in_rect(px,py,x+w-128,detail+94,120,16)){diskmgr_prepare(&manager,STORAGE_VOLUME_RENAME);dirty=1;}
                }
            }
            buttons=mouse.buttons;
        }
        char key=api->read_char_nonblock();
        if(manager.confirm_operation){
            if(key=='\n'||key=='\r'){diskmgr_confirm(&manager,api);dirty=1;}
            else if(key==27){manager.confirm_operation=manager.confirm_id=0;manager.status="Change cancelled";dirty=1;}
            else if(key&&manager.confirm_operation==STORAGE_PARTITION_FORMAT){
                usize n=0;while(manager.confirm_label[n])n++;
                if(key==8&&n)manager.confirm_label[n-1]=0;
                else if(key>=32&&key<=126&&n+1<sizeof(manager.confirm_label)){manager.confirm_label[n]=key;manager.confirm_label[n+1]=0;}
                dirty=1;
            }
        }else if(manager.confirm_id){
            if(key=='\n'||key=='\r')action=1;
            if(key==27){manager.confirm_id=0;manager.status="Unmount cancelled";dirty=1;}
        }else if(manager.menu_open){
            if(key==27){manager.menu_open=0;dirty=1;}
            int list[MENU_MOST],n=menu_entries(list);
            if(key=='\n'||key=='\r'){menu_choose(api,manager.menu_at);dirty=1;}
            if(key==KEY_DOWN||key==KEY_UP){manager.menu_at=(manager.menu_at+(key==KEY_DOWN?1:n-1))%n;dirty=1;}
        }else if(manager.editing||manager.create_open){
            char* value=manager.editing==2?manager.layout.first:manager.editing==3?manager.layout.last:manager.editing==4?manager.label:manager.mount_path;
            usize cap=manager.editing==2||manager.editing==3?24:manager.editing==4?sizeof(manager.label):sizeof(manager.mount_path);
            usize n=0;while(value[n])n++;
            if(key==27){manager.editing=0;manager.create_open=0;}
            else if(key=='\n'||key=='\r'){
                if(manager.create_open)create_next();
                else manager.editing=0;
            }
            else if(key=='\t'&&(manager.editing==2||manager.editing==3))manager.editing=manager.editing==2?3:2;
            else if(key==8&&n)value[n-1]=0;
            else if(key>=32&&key<=126&&n+1<cap&&
                    ((manager.editing!=2&&manager.editing!=3)||(key>='0'&&key<='9'))){value[n]=key;value[n+1]=0;}
            if(key)dirty=1;
        }else{
            if(key==27||key=='q'||key=='Q')running=0;
            if(key=='1')tab=STORAGE_DISKS;
            if(key=='2')tab=STORAGE_PARTITIONS;
            if(key=='3')tab=STORAGE_VOLUMES;
            if(key==KEY_UP)move=-1;
            if(key==KEY_DOWN)move=1;
            if(key=='r'||key=='R')refresh=1;
            if(key=='s'||key=='S')rescan=1;
            if(key=='[')page=-1;
            if(key==']')page=1;
            if(key=='m'||key=='M')action=1;
            if(manager.kind==STORAGE_PARTITIONS){
                int extent_move=key==KEY_LEFT?-1:key==KEY_RIGHT?1:0;
                if(extent_move){int index=(int)manager.layout.selected+extent_move;if(index>=0)disklayout_select(&manager.layout,(u32)index);dirty=1;}
                if(key=='c'||key=='C'){begin_create();dirty=1;}
                if((key=='\n'||key=='\r')&&manager.count&&!manager.loading){
                    int row=(int)manager.selected-top;open_menu(x+split_width(w)+24,y+46+(row<0?0:row)*DISK_ROW_HEIGHT+20,x,y,w,h);dirty=1;
                }
            }
            if(manager.kind==STORAGE_VOLUMES&&(key=='n'||key=='N')){diskmgr_prepare(&manager,STORAGE_VOLUME_RENAME);dirty=1;}
        }
        if(tab){diskmgr_begin(&manager,tab,0);top=0;dirty=1;}
        if(move){int index=(int)manager.selected+move;if(index>=0)diskmgr_select(&manager,(u32)index,now);dirty=1;}
        if(page&&!manager.loading){
            if(page<0&&manager.page>=DISKMGR_ROWS){diskmgr_begin(&manager,manager.kind,manager.page-DISKMGR_ROWS);top=0;dirty=1;}
            if(page>0&&manager.has_next&&manager.page<0xffffffffU-2U*DISKMGR_ROWS){diskmgr_begin(&manager,manager.kind,manager.page+DISKMGR_ROWS);top=0;dirty=1;}
        }
        if(refresh){diskmgr_begin(&manager,manager.kind,manager.page);top=0;dirty=1;}
        if(rescan){diskmgr_action(&manager,api,STORAGE_RESCAN);top=0;dirty=1;}
        if(action&&manager.kind==STORAGE_VOLUMES&&manager.count){
            diskmgr_action(&manager,api,manager.rows[manager.selected].info.volume.mount_path[0]?STORAGE_UNMOUNT:STORAGE_MOUNT);dirty=1;
        }
        visible=manager.kind==STORAGE_PARTITIONS?disk_rows(h):(h-214)/24;if(visible<1)visible=1;
        if((int)manager.selected<top)top=(int)manager.selected;
        if((int)manager.selected>=top+visible)top=(int)manager.selected-visible+1;
        if(dirty&&running){draw(&c,x,y,w,h,top,visible);gui_present(&c);dirty=0;}
        gui_idle(api);
    }
    gui_canvas_close(&c);api->desktop_start(DESKTOP_DISCONNECT);
}
