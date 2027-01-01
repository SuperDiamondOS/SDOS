#include "storage_view.h"
#include "storage_reader.h"

struct ReaderReport {const struct KernelApi* api;usize length;int overflow;char text[16384];};
static void reader_text(struct ReaderReport* r,const char* s){
    r->api->print(s);
    while(*s){if(r->length+1<sizeof(r->text))r->text[r->length++]=*s;else r->overflow=1;s++;}
    r->text[r->length]=0;
}
static void reader_number(struct ReaderReport* r,const char* label,unsigned long long n){
    char b[24];reader_text(r,label);diskui_number(b,n);reader_text(r,b);
}
static void reader_signed(struct ReaderReport* r,const char* label,int n){
    reader_text(r,label);if(n<0)reader_text(r,"-");
    reader_number(r,"",n<0?0ULL-(unsigned long long)(long long)n:(unsigned int)n);
}
static void reader_hex(struct ReaderReport* r,const char* label,const unsigned char* bytes){
    static const char digits[]="0123456789ABCDEF";char b[33];
    for(u32 i=0;i<16;i++){b[2*i]=digits[bytes[i]>>4];b[2*i+1]=digits[bytes[i]&15];}
    b[32]=0;reader_text(r,label);reader_text(r,b);reader_text(r,"\n");
}
static const char* reader_stage(u32 stage){
    static const char* names[]={"none","clear","chip","detect","settle","identity","power","command","capacity","clock","verify","ready"};
    return stage<sizeof(names)/sizeof(*names)?names[stage]:"unknown";
}
static void reader_report(const struct KernelApi* api,const char* path){
    static struct ReaderReport report;
    struct ReaderReport* out=&report;out->api=api;out->length=0;out->overflow=0;
    reader_text(out,"READER cached kernel-pinned diagnostics v1 (no probe/rescan/reset)\n");
    u32 found=0;
    for(u32 index=0;index<64;index++){
        struct StorageReaderRequest r={.size=sizeof(r),.index=index};
        int rc=api->storage_control(STORAGE_READER,&r,sizeof(r));
        if(rc==STORAGE_END)break;
        reader_number(out,"Disk ",index);reader_text(out," driver=");
        char driver[32];diskui_copy(driver,r.driver,sizeof(driver));reader_text(out,driver);
        reader_number(out," bus=",r.bus);reader_number(out," location=",r.location);
        if(rc){reader_text(out," status=");reader_text(out,diskui_error(rc));reader_text(out,"\n");
            if(rc==STORAGE_UNSUPPORTED||rc==STORAGE_BUSY)continue;
            break;
        }
        found++;struct RtsxInfo* d=&r.info;
        reader_number(out," info_size=",d->size);reader_number(out," version=",d->version);
        reader_number(out,"\n  flags=",d->flags);
        reader_text(out,d->flags&RTSX_INFO_READY?" ready":" not-ready");
        if(d->flags&RTSX_INFO_REBOOT_REQUIRED)reader_text(out," REBOOT_REQUIRED (DMA quarantine retained)");
        reader_signed(out," last_error=",d->last_error);
        reader_number(out," rca=",d->rca);reader_number(out," sectors=",d->sectors);reader_text(out,"\n");
        if(d->size>=RTSX_INFO_RESPONSE_SIZE){
            reader_number(out,"  response requested=",d->response_requested);
            reader_number(out," required=",d->response_required);reader_signed(out," actual=",d->response_actual);reader_text(out,"\n");
        }
        if(d->size>=sizeof(*d)){
            reader_number(out,"  init stage=",d->init_stage);reader_text(out," (");reader_text(out,reader_stage(d->init_stage));reader_text(out,")");
            if(d->init_stage==RTSX_STAGE_COMMAND)reader_number(out," CMD",d->init_command);
            reader_signed(out," error=",d->init_error);
            reader_number(out," response requested=",d->init_response_requested);
            reader_number(out," required=",d->init_response_required);reader_signed(out," actual=",d->init_response_actual);reader_text(out,"\n");
        }else reader_text(out,"  init snapshot unavailable (older driver)\n");
        reader_hex(out,"  CID=",d->cid);reader_hex(out,"  CSD=",d->csd);
    }
    if(!found)reader_text(out,"No cached reader report available.\n");
    reader_text(out,"Errors: 0=OK -1=transport -2=timeout -3=card -4=absent -5=unsupported -6=protected -7=busy -8=changed\n");
    if(path){
        if(out->overflow){api->print("Report exceeds buffer; file not written.\n");return;}
        if(!api->fs_write_file){api->print("Report file API unavailable.\n");return;}
        int rc=api->fs_write_file(path,out->text,out->length);
        if(rc){api->print("Report file write failed: ");api->print(diskui_error(rc));api->print("\n");}
        else {api->print("Report written to ");api->print(path);api->print("\n");}
    }
}

static void safe(const struct KernelApi* api,const char* value,usize cap){
    char line[81];if(cap>sizeof(line))cap=sizeof(line);diskui_copy(line,value,cap);api->print(line);
}
static void number(const struct KernelApi* api,unsigned long long n){char b[24];diskui_number(b,n);api->print(b);}
static void capacity(const struct KernelApi* api,unsigned long long sectors,int known){char b[32];diskui_capacity(b,sectors,known);api->print(b);}
static void error(const struct KernelApi* api,int rc){api->print(diskui_error(rc));api->print("\n");}
static void flags(const struct KernelApi* api,u32 f){
    api->print(" | ");api->print(diskui_access(f));
    if(f&STORAGE_PROTECTED)api->print(" | protected");
    if(f&STORAGE_UNSUPPORTED_LBA)api->print(" | unsupported LBA");
}
static void print_space(const struct KernelApi* api,int rc,const struct StorageSpaceRequest* r){
    if(rc==STORAGE_BUSY){api->print("Calculating allocation counts; retry SPACE later.\n");return;}
    if(rc){error(api,rc);return;}
    char b[32];api->print("Total ");diskui_bytes(b,r->total_bytes);api->print(b);
    api->print(" | used ");diskui_bytes(b,r->used_bytes);api->print(b);
    api->print(" | free ");diskui_bytes(b,r->free_bytes);api->print(b);api->print(" (verified)\n");
}
static void list(const struct KernelApi* api,u32 kind){
    api->print(kind==STORAGE_DISKS?"DISKS\n":kind==STORAGE_PARTITIONS?"PARTITIONS\n":"VOLUMES\n");
    for(u32 i=0;i<65536U;i++){
        struct StorageRequest r;int rc=diskui_query(api,kind,i,&r);
        if(rc==STORAGE_END){if(!i)api->print("  None\n");return;}
        if(rc){error(api,rc);return;}
        if(kind==STORAGE_DISKS){
            struct StorageDiskInfo* d=&r.info.disk;
            api->print("Disk ");number(api,d->id);api->print(" ");safe(api,d->name,sizeof(d->name));
            api->print(" | ");api->print(diskui_class(d->disk_class));api->print(" / ");api->print(diskui_medium(d->medium));
            api->print(" | ");capacity(api,d->sectors,(d->flags&STORAGE_CAPACITY_KNOWN)!=0);flags(api,d->flags);
            api->print("\n  table=");safe(api,d->table,sizeof(d->table));
            api->print(" driver=");safe(api,d->driver,sizeof(d->driver));api->print("\n");
        }else if(kind==STORAGE_PARTITIONS){
            struct StoragePartitionInfo* p=&r.info.partition;
            api->print("Partition ");number(api,p->id);api->print(" | disk ");number(api,p->disk_id);
            api->print(" | ");safe(api,p->label,sizeof(p->label));api->print(" | ");capacity(api,p->sectors,p->sectors!=0);flags(api,p->flags);
            api->print("\n  start sector=");number(api,p->first_sector);api->print(" sectors=");number(api,p->sectors);
            api->print(" table=");safe(api,p->table,sizeof(p->table));api->print(" UUID=");safe(api,p->uuid,sizeof(p->uuid));api->print("\n");
        }else{
            struct StorageVolumeInfo* v=&r.info.volume;
            api->print("Volume ");number(api,v->id);api->print(" | disk ");number(api,v->disk_id);
            api->print(" | ");safe(api,v->filesystem,sizeof(v->filesystem));api->print(" | ");safe(api,v->label,sizeof(v->label));
            api->print(" | ");safe(api,*v->mount_path?v->mount_path:"(unmounted)",sizeof(v->mount_path));flags(api,v->flags);api->print("\n  extent ");
            capacity(api,v->sectors,v->sectors!=0);api->print("; allocation: ");
            if(*v->mount_path&&!v->mount_path[31]){struct StorageSpaceRequest space;rc=diskui_space(api,v->mount_path,&space);print_space(api,rc,&space);}
            else api->print("not available while unmounted\n");
        }
        if(api->yield)api->yield();
    }
    api->print("List limit reached.\n");
}
static void help(const struct KernelApi* api){
    api->print("DISKCLI READER [-o <report-file>] (cached only; -o writes only the named file)\n");
    api->print("DISKCLI [LIST | DISKS | PARTITIONS | VOLUMES]\nDISKCLI SPACE <mount-root>\nDISKCLI REFRESH\nDISKCLI MOUNT <volume-id> [/mnt/name] [RO]\nDISKCLI UNMOUNT <volume-id>\nMount/unmount/refresh require superadmin; protected mounts cannot change.\n"
               "DISKCLI CREATE <disk-id> <size in MiB|MAX> <label>   new FAT32 partition in unused space\n"
               "DISKCLI FORMAT <partition-id> <label> YES            erases that partition\n"
               "DISKCLI DELETE <partition-id> YES                    removes that partition\n"
               "DISKCLI TABLE <disk-id> MBR|GPT YES                  erases the WHOLE DISK: an empty partition table\n"
               "DISKCLI MOVE <partition-id> <start in MiB|FRONT|BACK> YES   to another place on the disk\n"
               "DISKCLI RESIZE <partition-id> <size in MiB|MAX> YES         with the files in it (FAT32, SDFS)\n"
               "A POWER CUT DURING MOVE OR RESIZE CAN DESTROY EVERYTHING ON THE PARTITION.\n"
               "These need superadmin, and the partition unmounted. System, data and bootable partitions are refused.\nSMART API unavailable.\nCapacity uses FAT allocation counts, not a file traversal.\n");
}
static int find_partition(const struct KernelApi* api,u32 id,struct StoragePartitionInfo* out){
    struct StorageRequest r;
    for(u32 i=0;!diskui_query(api,STORAGE_PARTITIONS,i,&r);i++)if(r.info.partition.id==id){*out=r.info.partition;return 1;}
    return 0;
}
static int find_disk(const struct KernelApi* api,u32 id,struct StorageRequest* r){
    for(u32 i=0;!diskui_query(api,STORAGE_DISKS,i,r);i++)if(r->info.disk.id==id)return 1;
    return 0;
}
static void where_mounted(const struct KernelApi* api,u32 partition){
    struct StorageRequest r;
    for(u32 i=0;!diskui_query(api,STORAGE_VOLUMES,i,&r);i++)if(r.info.volume.partition_id==partition&&*r.info.volume.mount_path){
        api->print("Mounted at ");safe(api,r.info.volume.mount_path,sizeof(r.info.volume.mount_path));api->print("\n");
    }
}
static void change(const struct KernelApi* api,u32 operation,u32 id,const char* label,int yes){
    struct StoragePartitionInfo p;struct StorageRequest disk;
    if(!find_partition(api,id,&p)||!find_disk(api,p.disk_id,&disk)){api->print("No such partition. See DISKCLI PARTITIONS.\n");return;}
    if(!yes){
        api->print("Everything on partition ");number(api,id);api->print(" (");capacity(api,p.sectors,1);api->print(", disk ");number(api,p.disk_id);
        api->print(") would be lost. Nothing was changed.\nTo do it, add YES at the end of the command.\n");where_mounted(api,id);return;
    }
    if(label)api->print("Formatting...\n");
    int rc=diskui_partition(api,operation,id,disk.flags,label);error(api,rc);
    if(rc==STORAGE_BUSY){where_mounted(api,id);api->print("Unmount it first: DISKCLI UNMOUNT <volume-id>\n");}
    if(!rc&&label)where_mounted(api,id);
}
static void place_line(const struct KernelApi* api,const char* label,unsigned long long first,unsigned long long sectors){
    api->print(label);api->print("from MiB ");number(api,first>>11);api->print(" to ");number(api,(first+sectors)>>11);api->print(", ");capacity(api,sectors,1);api->print("\n");
}
/* MOVE and RESIZE. */
static void place(const struct KernelApi* api,u32 id,int move,const char* value,int yes){
    static struct DiskuiPlace job;struct StoragePartitionInfo p;struct StorageRequest disk;unsigned long long from,to,first,sectors;u32 mib=0;
    int edge=move?(diskui_equal(value,"FRONT")?1:diskui_equal(value,"BACK")?2:0):diskui_equal(value,"MAX");
    if(!edge&&(!diskui_id(value,&mib)||mib>2097151U)){help(api);return;}
    if(!find_partition(api,id,&p)||!find_disk(api,p.disk_id,&disk)){api->print("No such partition. See DISKCLI PARTITIONS.\n");return;}
    diskui_room(api,&disk.info.disk,&p,&from,&to);
    first=p.first_sector;sectors=p.sectors;
    if(move)first=edge==1?from:edge==2?(to-sectors)&~2047ULL:(unsigned long long)mib<<11;
    else sectors=edge?to-first:(unsigned long long)mib<<11;
    if(move&&edge==2&&first<p.first_sector)first=p.first_sector;
    place_line(api,"Now:       ",p.first_sector,p.sectors);place_line(api,"Then:      ",first,sectors);place_line(api,"Free there: ",from,to-from);
    if(first==p.first_sector&&sectors==p.sectors){api->print("It is like that already.\n");return;}
    if(first<from||first+sectors>to){api->print("There is no room for that: other partitions or the end of the disk are in the way.\n");return;}
    diskui_place_warning(api);
    if(!yes){api->print("Nothing was changed. To do it, add YES at the end of the command.\n");where_mounted(api,id);return;}
    char last[80]={0};u32 percent=101;
    diskui_place_start(&job,api,id,disk.flags,first,sectors);
    while(diskui_place_running(&job)){
        const char* what=job.now.info.partition.label;
        if(*what&&(job.now.index!=percent||!diskui_equal(what,last))){
            if(*last&&!diskui_equal(what,last))api->print("\n");
            diskui_copy(last,what,sizeof(last));percent=job.now.index;
            api->print("\r  ");api->print(what);api->print(" ");number(api,percent);api->print("%   ");
        }
        if(api->thread_wait)(void)api->thread_wait(0,0,100);else if(api->yield)api->yield();
    }
    if(*last)api->print("\n");
    api->print(diskui_place_error(job.result));api->print("\n");
    if(job.result==STORAGE_BUSY){where_mounted(api,id);api->print("Unmount it first: DISKCLI UNMOUNT <volume-id>\n");}
    if(!job.result)where_mounted(api,id);
}
static void new_table(const struct KernelApi* api,u32 id,const char* table,int yes){
    struct StorageRequest d,r;u32 parts=0,mounted=0;
    if(!find_disk(api,id,&d)){api->print("No such disk. See DISKCLI DISKS.\n");return;}
    for(u32 i=0;!diskui_query(api,STORAGE_PARTITIONS,i,&r);i++)if(r.info.partition.disk_id==id)parts++;
    for(u32 i=0;!diskui_query(api,STORAGE_VOLUMES,i,&r);i++)if(r.info.volume.disk_id==id&&*r.info.volume.mount_path){
        mounted++;api->print("Volume ");number(api,r.info.volume.id);api->print(" is mounted at ");safe(api,r.info.volume.mount_path,sizeof(r.info.volume.mount_path));api->print("\n");
    }
    if(!yes){
        api->print("EVERYTHING on disk ");number(api,id);api->print(" (");safe(api,d.info.disk.name,sizeof(d.info.disk.name));api->print(", ");
        capacity(api,d.info.disk.sectors,(d.info.disk.flags&STORAGE_CAPACITY_KNOWN)!=0);api->print(") would be lost: ");number(api,parts);
        api->print(parts==1?" partition":" partitions");api->print(". Nothing was changed.\nTo do it, add YES at the end of the command.\n");return;
    }
    int rc=diskui_table(api,id,d.flags,table);error(api,rc);
    if(rc==STORAGE_BUSY&&mounted)api->print("Unmount these volumes first: DISKCLI UNMOUNT <volume-id>\n");
    if(!rc)api->print("The disk is empty now. New partitions: DISKCLI CREATE\n");
}
static void create(const struct KernelApi* api,u32 id,const char* size,const char* label){
    struct StorageRequest d;static struct StoragePartitionInfo parts[64];u32 count=0,mib=0;
    int max=diskui_equal(size,"MAX");
    if(!max&&(!diskui_id(size,&mib)||mib>2097151U)){help(api);return;}
    if(!find_disk(api,id,&d)){api->print("No such disk. See DISKCLI DISKS.\n");return;}
    if(!(d.info.disk.flags&STORAGE_CAPACITY_KNOWN)){api->print("The size of this disk is unknown.\n");return;}
    struct StorageRequest r;
    for(u32 i=0;!diskui_query(api,STORAGE_PARTITIONS,i,&r);i++)if(r.info.partition.disk_id==id){
        if(count==64){error(api,STORAGE_LIMIT);return;}
        parts[count++]=r.info.partition;
    }
    /* The largest gap for MAX, else the first that is large enough; both start on a MiB. */
    unsigned long long end=d.info.disk.sectors,want=(unsigned long long)mib<<11,first=0,last=0;
    if(end>0x100000000ULL)end=0x100000000ULL;
    if(diskui_equal(d.info.disk.table,"GPT")&&end>33)end-=33;       /* its second copy */
    for(u32 i=0;i<=count;i++){
        unsigned long long from=i<count?parts[i].first_sector+parts[i].sectors:2048,to=end;
        from=(from+2047U)&~2047ULL;
        for(u32 j=0;j<count;j++){
            unsigned long long a=parts[j].first_sector,b=a+parts[j].sectors;
            if(from>=a&&from<b)to=0;
            else if(a>=from&&a<to)to=a;
        }
        if(to<=from)continue;
        if(max?to-from>last-first:(to-from>=want&&!last)){first=from;last=max?to:from+want;}
    }
    if(max)last=first+((last-first)&~2047ULL);
    if(last<=first){api->print("Not enough unused space next to each other on this disk.\n");return;}
    int rc=diskui_create(api,id,d.flags,first,last-1);
    if(rc){error(api,rc);return;}
    u32 made=0;
    for(u32 i=0;!diskui_query(api,STORAGE_PARTITIONS,i,&r);i++)if(r.info.partition.disk_id==id&&r.info.partition.first_sector==first)made=r.info.partition.id;
    api->print("Created partition ");number(api,made);api->print(" | ");capacity(api,last-first,1);api->print("\n");
    change(api,STORAGE_PARTITION_FORMAT,made,label,1);
}
static int arguments(const char* p,char args[4][64]){
    int count=0;if(!p)return 0;
    while(*p){
        while(*p==' '||*p=='\t')p++;
        if(!*p)break;
        if(count==4)return -1;
        int n=0,quote=*p=='"';if(quote)p++;
        while(*p&&(quote?*p!='"':*p!=' '&&*p!='\t')){if(n==63)return -1;args[count][n++]=*p++;}
        if(quote){if(*p!='"')return -1;p++;if(*p&&*p!=' '&&*p!='\t')return -1;}
        args[count++][n]=0;
    }
    return count;
}
void app_main(const struct KernelApi* api){
    if(!api->storage_control){api->print("DISKCLI: Storage API unavailable.\n");return;}
    char args[4][64]={{0}};int argc=arguments(api->get_command_line?api->get_command_line():"",args);
    if(argc<0){help(api);return;}
    if((argc==1||argc==3)&&diskui_equal(args[0],"READER")){
        if(argc==3&&(!diskui_equal(args[1],"-o")||!args[2][0])){help(api);return;}
        reader_report(api,argc==3?args[2]:0);return;
    }
    if(!argc||(argc==1&&diskui_equal(args[0],"LIST"))){list(api,STORAGE_DISKS);list(api,STORAGE_PARTITIONS);list(api,STORAGE_VOLUMES);return;}
    if(argc==1){
        if(diskui_equal(args[0],"DISKS")){list(api,STORAGE_DISKS);return;}
        if(diskui_equal(args[0],"PARTITIONS")){list(api,STORAGE_PARTITIONS);return;}
        if(diskui_equal(args[0],"VOLUMES")){list(api,STORAGE_VOLUMES);return;}
        if(diskui_equal(args[0],"REFRESH")||diskui_equal(args[0],"RESCAN")){error(api,diskui_change(api,STORAGE_RESCAN,0,0,0));return;}
    }
    if(argc==2&&diskui_equal(args[0],"SPACE")){
        struct StorageSpaceRequest r;int rc=STORAGE_BUSY;u32 start=api->uptime_ms?api->uptime_ms():0;
        for(u32 calls=0;calls<4096U&&rc==STORAGE_BUSY;calls++){
            if(api->read_char_nonblock&&api->read_char_nonblock()==27){api->print("Space query cancelled; cached scan progress retained.\n");return;}
            rc=diskui_space(api,args[1],&r);
            if(rc==STORAGE_BUSY&&!calls)api->print(api->read_char_nonblock?"Calculating allocation counts (Esc cancels)...\n":"Calculating allocation counts...\n");
            if(rc!=STORAGE_BUSY||!api->yield||!api->uptime_ms||(u32)(api->uptime_ms()-start)>=10000U)break;
            api->yield();
        }
        if(rc==STORAGE_BUSY)api->print("Wait budget reached; filesystem scan remains in progress.\n");
        print_space(api,rc,&r);return;
    }
    u32 id=0;
    if(argc==2&&diskui_equal(args[0],"UNMOUNT")&&diskui_id(args[1],&id)){
        error(api,diskui_change(api,STORAGE_UNMOUNT,id,0,0));return;
    }
    if(argc>=2&&diskui_equal(args[0],"MOUNT")&&diskui_id(args[1],&id)){
        const char* path=0;int readonly=0;
        for(int i=2;i<argc;i++){
            if(diskui_equal(args[i],"RO")){if(readonly){help(api);return;}readonly=1;}
            else if(!path)path=args[i];else {help(api);return;}
        }
        error(api,diskui_change(api,STORAGE_MOUNT,id,path,readonly));return;
    }
    if(argc==4&&diskui_equal(args[0],"CREATE")&&(diskui_id(args[1],&id)||diskui_equal(args[1],"0"))){create(api,id,args[2],args[3]);return;}
    int yes=argc>2&&diskui_equal(args[argc-1],"YES");
    if((argc==3||(argc==4&&yes))&&diskui_equal(args[0],"TABLE")&&(diskui_id(args[1],&id)||diskui_equal(args[1],"0"))&&
       (diskui_equal(args[2],"MBR")||diskui_equal(args[2],"GPT"))){new_table(api,id,diskui_equal(args[2],"GPT")?"GPT":"MBR",argc==4);return;}
    if((argc==3||(argc==4&&yes))&&diskui_equal(args[0],"FORMAT")&&diskui_id(args[1],&id)){change(api,STORAGE_PARTITION_FORMAT,id,args[2],argc==4);return;}
    if((argc==3||(argc==4&&yes))&&(diskui_equal(args[0],"MOVE")||diskui_equal(args[0],"RESIZE"))&&diskui_id(args[1],&id)){place(api,id,diskui_equal(args[0],"MOVE"),args[2],argc==4);return;}
    if((argc==2||(argc==3&&yes))&&diskui_equal(args[0],"DELETE")&&diskui_id(args[1],&id)){change(api,STORAGE_PARTITION_DELETE,id,0,yes);return;}
    help(api);
}
