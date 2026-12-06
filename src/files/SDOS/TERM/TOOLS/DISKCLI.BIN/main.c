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
    api->print("DISKCLI [LIST | DISKS | PARTITIONS | VOLUMES]\nDISKCLI SPACE <mount-root>\nDISKCLI REFRESH\nDISKCLI MOUNT <volume-id> [/mnt/name] [RO]\nDISKCLI UNMOUNT <volume-id>\nMount/unmount/refresh require superadmin; protected mounts cannot change.\nNo format, delete, partition editing, or raw writes. SMART API unavailable.\nCapacity uses FAT allocation counts, not a file traversal.\n");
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
    help(api);
}
