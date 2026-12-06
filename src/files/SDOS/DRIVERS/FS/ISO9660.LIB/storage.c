#include "iso9660.h"
#include "fs_driver.h"

/* Contexts belong to the pinned driver, not whichever task requested mount. */
struct IsoStorage {
    int used;
    struct PartitionProbe device;
    struct Iso9660Volume volume;
};
static struct IsoStorage iso_mounts[32];
static int storage_read_blocks(void* context,u32 lba,u32 count,void* out) {
    struct IsoStorage* s=context; u8* p=out;
    if(!count||count-1>0xffffffffU-lba)return 0;
    if(s->device.sectors&&((unsigned long long)lba+count>s->device.sectors))return 0;
    for(u32 i=0;i<count;i++)if(!s->device.read(s->device.disk_id,lba+i,p+i*512U))return 0;
    return 1;
}
static int storage_probe(const struct PartitionProbe* p,unsigned long long first,
                         unsigned long long sectors,struct StorageFsVolume* out) {
    if(!p||p->size<sizeof(*p)||!p->read||!out)return STORAGE_INVALID;
    if(first>0xffffffffU||sectors>0xffffffffU||
       (sectors&&first+sectors>0x100000000ULL))return STORAGE_UNSUPPORTED;
    if(p->sectors&&(first>=p->sectors||(sectors&&sectors>p->sectors-first)))return STORAGE_INVALID;
    if(!sectors)sectors=p->sectors?p->sectors-first:0x100000000ULL-first;
    if(sectors>0xffffffffU)sectors=0xfffffffcU;
    if(sectors<72||sectors>0xffffffffU)return 1;
    struct IsoStorage* s=0;
    for(u32 i=0;i<32;i++)if(!iso_mounts[i].used) { s=&iso_mounts[i]; break; }
    if(!s)return STORAGE_LIMIT;
    s->device=*p;
    if(!p->read(p->disk_id,(u32)first+64,s->volume.scratch))return STORAGE_IO;
    const u8* signature=s->volume.scratch;
    if(signature[1]!='C'||signature[2]!='D'||signature[3]!='0'||signature[4]!='0'||signature[5]!='1')return 1;
    if(!iso9660_driver()->mount(&s->volume,storage_read_blocks,s,(u32)first,(u32)sectors))return STORAGE_INVALID;
    s->used=1; *out=(struct StorageFsVolume){0};
    out->context=s; out->flags=STORAGE_READ_ONLY;
    for(u32 i=0;s->volume.label[i];i++)out->label[i]=s->volume.label[i];
    return 0;
}
static void storage_close(void* context) {
    for(u32 i=0;i<32;i++)if(context==&iso_mounts[i]) { iso_mounts[i].used=0; return; }
}
static int storage_stat(void* context,const char* path,usize* bytes,int* directory) {
    struct IsoStorage* s=context; struct Iso9660Node n;
    if(!s||!s->used||!bytes||!directory||!iso9660_driver()->stat(&s->volume,path,&n))return STORAGE_INVALID;
    *bytes=n.size; *directory=(int)n.is_directory; return 0;
}
struct IsoListing { usize index; struct FsDirEntry* out; int found; };
static int storage_entry(void* context,const struct Iso9660Node* node) {
    struct IsoListing* listing=context;
    if(listing->index) { listing->index--; return 1; }
    *listing->out=(struct FsDirEntry){0};
    for(u32 i=0;node->name[i]&&i+1<sizeof(listing->out->name);i++)listing->out->name[i]=node->name[i];
    listing->out->size=node->size; listing->out->is_directory=(u8)node->is_directory;
    listing->found=1; return 0;
}
static int storage_list(void* context,const char* path,usize index,struct FsDirEntry* out) {
    struct IsoStorage* s=context; struct IsoListing listing={index,out,0};
    if(!s||!s->used||!out)return STORAGE_INVALID;
    if(!iso9660_driver()->list(&s->volume,path,storage_entry,&listing))return STORAGE_IO;
    return listing.found;
}
static int storage_read(void* context,const char* path,usize offset,void* out,usize length,usize* read) {
    struct IsoStorage* s=context; u32 n=0;
    if(read)*read=0;
    if(!s||!s->used||!read||offset>0xffffffffU||length>0xffffffffU)return STORAGE_INVALID;
    int ok=iso9660_driver()->read_area(&s->volume,path,(u32)offset,out,(u32)length,&n);
    *read=n; return ok?0:STORAGE_IO;
}
const struct StorageFsDriver* storage_fs_driver(void) {
    static const struct StorageFsDriver driver={STORAGE_FS_ABI,"ISO9660",storage_probe,storage_close,storage_stat,storage_list,storage_read};
    return &driver;
}
