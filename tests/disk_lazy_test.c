/* Collected writes of the disk layer against a model: every read, and the drive after everything was written. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned now=1;
unsigned task_millis(void){return now;}
#define LAZY_REGION 8U
#include "../src/kernel/core/disk/disk.c"
enum { N=6000 };
static u8 drive[2][N*512],model[2][N*512];
static u32 writes,last_lba,cost;                         /* cost: ms for each sector written */
static int sorted=1,fail,watch;
static int one(void* c,u32 lba,void* out){if(lba>=N||fail)return 0;memcpy(out,drive[(usize)c]+lba*512,512);return 1;}
static int put(void* c,u32 lba,const void* in){
    if(lba>=N||fail)return 0;
    writes++;now+=cost;if(watch){if(lba<last_lba)sorted=0;last_lba=lba;}
    memcpy(drive[(usize)c]+lba*512,in,512);return 1;
}
static int many(void* c,u32 lba,u32 n,void* out){for(u32 i=0;i<n;i++)if(!one(c,lba+i,(u8*)out+i*512))return 0;return 1;}
static int put_many(void* c,u32 lba,u32 n,const void* in){for(u32 i=0;i<n;i++)if(!put(c,lba+i,(const u8*)in+i*512))return 0;return 1;}
static void fill(u8* p,u32 n){for(u32 i=0;i<n*512;i++)p[i]=(u8)rand();}
static u8 a[200*512],b[200*512];
static void run(int with_cache,int with_bulk,u32 room,int steps){
    disk_reset();lazy_on=0;lazy_count=0;cache_lines=0;
    for(usize d=0;d<2;d++){
        fill(drive[d],N);memcpy(model[d],drive[d],sizeof(drive[d]));
        u32 id=disk_register("t",one,put,(void*)d);assert(id==d);
        if(with_bulk)assert(disk_set_bulk(id,many,put_many));
        struct DiskMedia m={STORAGE_BLOCK,STORAGE_MEDIUM_UNKNOWN,STORAGE_CAPACITY_KNOWN,512,N};assert(disk_set_media(id,&m));
    }
    void* cache=aligned_alloc(4096,1U<<18);void* lazy=aligned_alloc(4096,1U<<20);
    if(with_cache)disk_cache_start(cache,1U<<18);
    disk_lazy_start(lazy,room);assert(lazy_room);
    for(int k=0;k<steps;k++){
        u32 d=(u32)rand()%2,n=rand()%4?1U+(u32)rand()%8:1U+(u32)rand()%150,lba=(u32)rand()%(rand()%2?300:N-n);
        switch(rand()%12){
        case 0:case 1:case 2:case 3:fill(a,1);assert(disk_write_lazily(d,lba,a));memcpy(model[d]+lba*512,a,512);break;
        case 4:fill(a,n);assert((rand()%2?disk_write_sectors:disk_write_piece)(d,lba,n,a));memcpy(model[d]+lba*512,a,n*512);break;
        case 5:fill(a,1);assert(disk_write_sector(d,lba,a));memcpy(model[d]+lba*512,a,512);break;
        case 6:case 7:assert(disk_read_sector(d,lba,b));assert(!memcmp(b,model[d]+lba*512,512));break;
        case 8:case 9:assert(disk_read_sectors(d,lba,n,b));assert(!memcmp(b,model[d]+lba*512,n*512));break;
        case 10:now+=(u32)rand()%400;break;
        default:if(rand()%40)assert(!disk_lazy(1));
            else{assert(!disk_lazy(0));assert(!memcmp(drive,model,sizeof(drive)));}
        }
    }
    assert(!disk_lazy(0));assert(!memcmp(drive,model,sizeof(drive)));
    cache_lines=0;lazy_room=0;free(cache);free(lazy);
}
int main(void){
    for(int s=0;s<8;s++){srand((unsigned)s);cost=s%3?0:90;run(s&1,s&2,s&4?1U<<20:70000U,60000);}
    cost=0;
    /* Times around the wrap of the clock. */
    now=0xffffe000U;srand(99);run(1,1,1U<<20,60000);

    void* lazy=aligned_alloc(4096,1U<<20);disk_lazy_start(lazy,1U<<20);
    fill(a,8);assert(!disk_lazy(1));writes=0;
    /* Many changes of few places are written once, in order, after LAZY_MS and not before. */
    for(int i=0;i<1000;i++){a[0]=(u8)i;assert(disk_write_lazily(0,500U-(u32)(i%5)*100U,a));}
    assert(!writes);for(u32 i=0;i<LAZY_MS-1;i++){now++;assert(!disk_lazy(1));}assert(disk_read_sector(0,1,b)&&!writes);
    watch=1;last_lba=0;now++;assert(disk_read_sector(0,1,b)&&writes==5&&sorted);watch=0;
    /* Nobody uses a drive: the one who asks writes them out. */
    assert(!disk_lazy(1)&&disk_write_lazily(0,7,a));for(u32 i=0;i<LAZY_LATE_MS-1;i++){now++;assert(!disk_lazy(1)&&writes==5);}now++;assert(!disk_lazy(1)&&writes==6);
    /* Nobody asks any more: written with the next use, and from then on at once. */
    assert(disk_write_lazily(0,8,a));now+=10000;assert(disk_read_sector(0,1,b)&&writes==7);
    assert(disk_write_lazily(0,9,a)&&writes==8);
    /* A slow drive writes one region, then others may use it; reads see what is left; new changes wait for the next round. */
    assert(!disk_lazy(1));writes=0;for(u32 i=0;i<20;i++){a[0]=(u8)i;assert(disk_write_lazily(0,3000U+i*2U,a));}
    for(u32 i=0;i<LAZY_MS;i++){now++;assert(!disk_lazy(1));}cost=90;assert(disk_read_sector(0,1,b)&&writes==4&&lazy_count==16);
    assert(disk_read_sector(0,1,b)&&writes==4);a[0]=77;assert(disk_write_lazily(0,3000,a)&&disk_write_lazily(0,2,a)&&lazy_count==18&&writes==4);now+=360*LAZY_PAUSE-1;assert(disk_read_sector(0,1,b)&&writes==4);assert(disk_read_sector(0,3038,b)&&b[0]==19&&drive[0][3038*512]!=19);
    now++;assert(disk_read_sector(0,1,b)&&writes==8&&drive[0][3000*512]==0);
    for(u32 i=0;i<3;i++){now+=360*LAZY_PAUSE;assert(!disk_lazy(1)&&disk_read_sector(0,1,b));}
    assert(writes==20&&lazy_count==2);now+=9000;assert(!disk_lazy(1)&&disk_read_sector(0,1,b)&&writes==20);
    assert(!disk_lazy(0)&&writes==22&&!lazy_count&&drive[0][3000*512]==77&&drive[0][2*512]==77);for(u32 i=1;i<20;i++)assert(drive[0][(3000U+i*2U)*512]==i);
    cost=0;
    /* A failed write is reported, and what was meant for one medium never reaches another. */
    assert(!disk_lazy(1)&&disk_write_lazily(0,10,a));fail=1;assert(disk_lazy(0)==-1);fail=0;
    assert(!disk_lazy(1)&&disk_write_lazily(1,11,a));u32 before=writes;g_disks[1].media_generation++;
    assert(disk_read_sector(1,11,b)&&!memcmp(b,drive[1]+11*512,512));assert(disk_lazy(0)==-1&&writes==before);
    /* A drive that cannot be written to says so at once. */
    struct DiskMedia m=g_disks[1].media;m.flags|=STORAGE_READ_ONLY;assert(disk_set_media(1,&m)&&!disk_lazy(1)&&!disk_write_lazily(1,3,a));
    free(lazy);puts("PASS: collected writes: reads, order, times, slices, failures, changed media");
}
