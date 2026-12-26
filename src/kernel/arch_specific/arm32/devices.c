#include "platform.h"
#include "virtio_mmio.h"
#include "disk.h"

static u32 be32(const u8* p){return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];}
static int equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int compatible(const u8* p,u32 size,const char* match) {
    for(u32 i=0;i<size;) {
        u32 end=i;while(end<size&&p[end])end++;
        if(end==size)return 0;
        if(equal((const char*)p+i,match))return 1;
        i=end+1;
    }
    return 0;
}
int arm_devices(const u8* dtb,struct ArmDevices* d) {
    *d=(struct ArmDevices){0};
    if(be32(dtb)!=0xd00dfeed)return -1;
    u32 size=be32(dtb+4),so=be32(dtb+8),strings=be32(dtb+12);
    if(size<40||size>0x100000||so>=size||strings>=size)return -1;
    struct Node {u32 address,size,size_high;int virtio,memory,rtc;} nodes[32];int depth=-1;
    const u8* p=dtb+so;const u8* end=dtb+size;
    while(p+4<=end) {
        u32 token=be32(p);p+=4;
        if(token==1){if(++depth>=32)return -1;nodes[depth]=(struct Node){0};while(p<end&&*p)p++;if(p==end)return -1;p++;}
        else if(token==2) {
            if(depth<0)return -1;
            struct Node n=nodes[depth--];
            if(n.memory&&n.address==0x40000000){d->ram_size=n.size;d->ram_high=n.size_high;}
            if(n.rtc)d->rtc=n.address;
            if(n.virtio&&n.address&&!n.size_high&&n.size>=0x200) {
                volatile u32* r=(volatile u32*)(usize)n.address;
                if(r[0]==0x74726976&&r[1]==2) {
                    if(r[2]==2&&!d->block)d->block=n.address;
                    if(r[2]==1&&!d->net)d->net=n.address;
                    if(r[2]==25&&!d->sound)d->sound=n.address;
                    if(r[2]==16&&!d->gpu)d->gpu=n.address;
                    if(r[2]==18&&d->input_count<8)d->input[d->input_count++]=n.address;
                }
            }
        } else if(token==3) {
            if(depth<0||p+8>end)return -1;
            u32 length=be32(p),name=be32(p+4);p+=8;
            if(length>(u32)(end-p)||name>=size-strings)return -1;
            const char* key=(const char*)dtb+strings+name;
            const char* limit=(const char*)dtb+size;const char* k=key;while(k<limit&&*k)k++;
            if(k==limit)return -1;
            if(equal(key,"reg")&&depth==1&&length>=16&&!be32(p)) {
                nodes[depth].address=be32(p+4);nodes[depth].size=be32(p+12);nodes[depth].size_high=be32(p+8);
            }
            if(equal(key,"compatible")) {
                nodes[depth].virtio=compatible(p,length,"virtio,mmio");
                nodes[depth].rtc=compatible(p,length,"arm,pl031");
            }
            if(equal(key,"device_type")&&length==7&&compatible(p,length,"memory"))nodes[depth].memory=1;
            p+=length;
        } else if(token==9)return 0;
        else if(token!=4)return -1;
        p=(const u8*)(((usize)p+3)&~3U);
    }
    return -1;
}

/* The bootstrap uses the same source only until the filesystem driver loads. */
#include "../../../files/SDOS/DRIVERS/DISK/VIRTIO.LIB/block.c"
