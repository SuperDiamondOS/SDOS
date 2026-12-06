#include "user_api.h"
#include "storage_api.h"
static int equal(const char* a,const char* b){while(*a&&*b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}return !*a&&!*b;}
static void hex(const struct KernelApi* api,unsigned long long n){char text[19]="0x";for(int i=0;i<16;i++)text[i+2]="0123456789ABCDEF"[(n>>((15-i)*4))&15];text[18]=0;api->print(text);}
static void dec(const struct KernelApi* api,u32 n){char b[12],s[12];int i=0,k=0;do{b[i++]=(char)('0'+n%10);n/=10;}while(n);while(i)s[k++]=b[--i];s[k]=0;api->print(s);}
static void flags(const struct KernelApi* a,u32 f){if(f&STORAGE_READ_ONLY)a->print(" readonly");if(f&STORAGE_NO_MEDIA)a->print(" no-medium");if(f&STORAGE_PROTECTED)a->print(" protected");if(f&STORAGE_UNSUPPORTED_LBA)a->print(" unsupported-LBA");if(f&STORAGE_BACKUP_TABLE)a->print(" recovered-backup");}
static const char* access_mode(u32 f){return (f&STORAGE_NO_MEDIA)?"No media":(f&STORAGE_READ_ONLY)?"Read-only":(f&STORAGE_CAPACITY_KNOWN)?"Read-write":"Unknown";}
static void help(const struct KernelApi* a){a->print("MOUNT DISKS | PARTITIONS | VOLUMES | LIST\nMOUNT ADD <volume-id> [/mnt/name] [RO]\nMOUNT REMOVE <volume-id>\nMOUNT RESCAN\nMount changes require superadmin. No formatting or partition writes.\nIDs are stable for this boot; UUIDs identify partitions across boots.\n");}
void app_main(const struct KernelApi* api){
    char arg[4][32]={{0}};int count=0;const char* p=api->get_command_line?api->get_command_line():"";
    while(p&&*p){while(*p==' '||*p=='\t')p++;if(!*p)break;if(count==4){help(api);return;}u32 n=0;char quote=0;if(*p=='"')quote=*p++;
        while(*p&&(quote?*p!=quote:*p!=' '&&*p!='\t')){if(n==31){help(api);return;}arg[count][n++]=*p++;}if(quote){if(*p!='"'){help(api);return;}p++;}count++;
    }
    if(!api->storage_control){api->print("Storage API unavailable.\n");return;}
    u32 op=STORAGE_VOLUMES;
    if(count&&equal(arg[0],"DISKS"))op=STORAGE_DISKS;
    else if(count&&equal(arg[0],"PARTITIONS"))op=STORAGE_PARTITIONS;
    else if(count&&(equal(arg[0],"ADD")||equal(arg[0],"REMOVE")||equal(arg[0],"RESCAN"))){
        struct StorageRequest r={0};r.size=sizeof(r);op=equal(arg[0],"ADD")?STORAGE_MOUNT:equal(arg[0],"REMOVE")?STORAGE_UNMOUNT:STORAGE_RESCAN;
        if(op!=STORAGE_RESCAN){if(count<2){help(api);return;}for(p=arg[1];*p;p++){if(*p<'0'||*p>'9'||r.id>429496728U){help(api);return;}r.id=r.id*10+(u32)(*p-'0');}}
        if(op==STORAGE_MOUNT){for(int i=2;i<count;i++)if(equal(arg[i],"RO"))r.flags|=STORAGE_READ_ONLY;else {u32 n=0;while((r.path[n]=arg[i][n]))n++;}}
        else if(count!=(op==STORAGE_RESCAN?1:2)){help(api);return;}
        int rc=api->storage_control(op,&r,sizeof(r));if(!rc)api->print("Storage operation complete.\n");else {api->print("Storage operation failed: ");api->print(rc==STORAGE_DENIED?"permission/protected mount":rc==STORAGE_BUSY?"mount point already exists":rc==STORAGE_IO?"I/O or no medium":rc==STORAGE_LIMIT?"capacity limit":"invalid or unsupported request");api->print("\n");}return;
    }else if(count&&!equal(arg[0],"LIST")&&!equal(arg[0],"VOLUMES")){help(api);return;}
    if(count>1){help(api);return;}
    for(u32 i=0;;i++){
        struct StorageRequest r={0};r.size=sizeof(r);r.index=i;int rc=api->storage_control(op,&r,sizeof(r));if(rc==STORAGE_END)break;if(rc){api->print("Storage query failed.\n");break;}
        if(op==STORAGE_DISKS){const struct StorageDiskInfo* d=&r.info.disk;api->print("Disk ");dec(api,d->id);api->print(" ");api->print(d->name);api->print(d->disk_class==STORAGE_REMOVABLE?" REMOVABLE":" BLOCK");
            const char* media[]={"unknown","CDROM","DVD","BLURAY","SD","USB"};api->print(" medium=");api->print(d->medium<6?media[d->medium]:"unknown");api->print(" sectors=");if(d->flags&STORAGE_CAPACITY_KNOWN)hex(api,d->sectors);else api->print("unknown");flags(api,d->flags);api->print(" table=");api->print(*d->table?d->table:"none");api->print(" status=");hex(api,(u32)d->table_status);api->print(" driver=");api->print(d->driver);
        }else if(op==STORAGE_PARTITIONS){const struct StoragePartitionInfo* d=&r.info.partition;api->print("Partition ");dec(api,d->id);api->print(" disk=");dec(api,d->disk_id);api->print(" ");api->print(d->table);api->print(" start=");hex(api,d->first_sector);api->print(" sectors=");hex(api,d->sectors);api->print(" UUID=");api->print(d->uuid);flags(api,d->flags);
        }else{const struct StorageVolumeInfo* d=&r.info.volume;api->print("Volume ");dec(api,d->id);api->print(" disk=");dec(api,d->disk_id);api->print(" ");api->print(d->filesystem);api->print(" label=\"");api->print(d->label);api->print("\" ");api->print(*d->mount_path?d->mount_path:"(unmounted)");flags(api,d->flags);}
        api->print("\n");
        if(op==STORAGE_DISKS){api->print("  Disk access: ");api->print(access_mode(r.info.disk.flags));api->print("\n");}
        if(op==STORAGE_VOLUMES){api->print("  Volume access: ");api->print(access_mode(r.info.volume.flags|(r.info.volume.sectors?STORAGE_CAPACITY_KNOWN:0)));api->print(" (includes mount read-only policy)\n");}
    }
}
