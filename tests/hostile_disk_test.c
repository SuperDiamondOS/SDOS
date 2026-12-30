/* Damaged SDFS volumes, as on a USB stick of somebody else. The checksums are
   made right again: they protect against accidents, not against a person. */
#define main engine_main
#include "sdfs_engine_test.c"
#undef main
static unsigned seed=1;
static unsigned next(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
static int count_names(void* ctx,const char* name,sdfs_size n,const struct SdfsStat* st){(void)st;*(unsigned*)ctx+=(unsigned)strlen(name)+(unsigned)n;return 0;}
int main(int argc,char** argv){
    unsigned rounds=argc>1?(unsigned)atoi(argv[1]):500,mounted=0,done=0;seed=(argc>2?(unsigned)atoi(argv[2]):7)|1;
    static unsigned char big[60000],out[70000];memset(big,'a',sizeof(big));
    for(int kind=0;kind<4;kind++){
        struct Disk d;init_disk(&d,256);test_compression=kind&2?SDFS_COMPRESSION_RLE:0;struct Sdfs* f=fresh(&d,kind&1);sdfs_size got;
        CHECK(sdfs_mkdir(f,"/dir"));CHECK(sdfs_create(f,"/dir/file"));CHECK(sdfs_write(f,"/dir/file",0,big,sizeof(big),&got));
        CHECK(sdfs_create(f,"/small"));CHECK(sdfs_write(f,"/small",0,"hello",5,&got));CHECK(sdfs_setattr(f,"/small","note","value",5));
        sdfs_unmount(f);
        unsigned pages[256],used=0;for(unsigned i=0;i<256;i++){const unsigned char* p=d.live+i*4096U;for(unsigned j=0;j<4096;j++)if(p[j]){pages[used++]=i;break;}}
        unsigned char* clean=malloc(d.bytes);memcpy(clean,d.live,d.bytes);
        for(unsigned r=0;r<rounds;r++,done++){
            memcpy(d.live,clean,d.bytes);unsigned edits=1+next()%3;
            while(edits--){
                unsigned id=pages[next()%used];unsigned char* p=d.live+id*4096U;static const sdfs_u64 odd[]={0,1,2,5,0x7f,0xff,0x4000,0xffffffffULL,0x100000000ULL,MAX64,MAX64-1};
                unsigned at=(next()&3)?next()%160:next()%4092;
                if(next()&1)wr64(p+(at>4084?4084:at),odd[next()%11]);else p[at]=(unsigned char)next();
                /* The superblock and the journal header have theirs elsewhere. */
                if(!memcmp(p,clean+id*4096U,4)&&rd32(clean+id*4096U+CRC_OFF)==sdfs_crc32(clean+id*4096U,CRC_OFF))seal(p);
                wr32(p+508,(id==1)?sdfs_crc32(p,508):rd32(p+508));
            }
            struct SdfsIo io=io_for(&d,1);f=0;
            if(sdfs_mount(&io,&f))continue;
            mounted++;unsigned total=0;struct SdfsStat st;sdfs_u64 size;
            (void)sdfs_list(f,"/",count_names,&total);(void)sdfs_list(f,"/dir",count_names,&total);(void)sdfs_listattrs(f,"/small",count_names,&total);
            (void)sdfs_stat(f,"/dir/file",&st);(void)sdfs_read(f,"/dir/file",0,out,sizeof(out),&got);(void)sdfs_read(f,"/dir/file",50000,out,sizeof(out),&got);
            (void)sdfs_getattr(f,"/small","note",out,sizeof(out),&size);(void)sdfs_append(f,"/dir/file",big,5000,&got);
            (void)sdfs_rename(f,"/small","/dir/other");(void)sdfs_resize(f,"/dir/file",100);(void)sdfs_delete(f,"/dir/file");(void)sdfs_create(f,"/new");
            sdfs_unmount(f);
        }
        free(clean);destroy(&d);
    }
    printf("PASS %u damaged SDFS volumes, %u of them still mounted\n",done,mounted);return 0;
}
