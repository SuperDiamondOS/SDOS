/* Damaged FAT32 volumes, as on a USB stick of somebody else. */
#define main metadata_regression_main
#include "fat32_metadata_test.c"
#undef main
#include <signal.h>
#include <unistd.h>
static u32 seed=1,round_now;
static u32 next(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
static void late(int s){(void)s;char t[64];int n=snprintf(t,sizeof(t),"FAIL round %u does not end\n",round_now);if(write(2,t,(size_t)n)<0){}_exit(3);}
int main(int argc,char** argv){
    u32 rounds=argc>1?(u32)atoi(argv[1]):300,mounted=0;u32 first=argc>3?(u32)atoi(argv[3]):0;u32 base=argc>2?(u32)atoi(argv[2]):7;
    static u8 big[9000],out[20000];memset(big,'b',sizeof(big));signal(SIGALRM,late);
    disk_reset();fixture(0);assert(fat32_init());
    assert(!fat32_mkdir("/dir"));assert(!fat32_write_file("/dir/A long file name.txt",big,sizeof(big)));assert(!fat32_write_file("/small.txt","hello",5));
    /* The reserved sectors, the start of both tables, and the first clusters. */
    usize kept=(33U+4U)*512U,data=1129U*512U,data_size=64U*512U,mirror=581U*512U;
    u8* clean=malloc((usize)SECTORS*512);memcpy(clean,images[0],(usize)SECTORS*512);
    for(round_now=first;round_now<rounds;round_now++){
        seed=(base*2654435761U)^(round_now*40503U+1U);if(!seed)seed=1;
        for(int i=0;i<4;i++)next();
        memcpy(images[0],clean,kept);memcpy(images[0]+mirror,clean+mirror,2048);memcpy(images[0]+data,clean+data,data_size);
        u32 edits=1+next()%4;
        while(edits--){
            static const u32 odd[]={0,1,2,3,4,5,0x7f,0xff,0xffff,0x0fffffff,0x0ffffff7,0x7fffffff,0x80000000,0xffffffff};u8* at;
            switch(next()%4){
                case 0:at=images[0]+512+11+next()%60;break;
                case 1:at=images[0]+33U*512U+(next()%32)*4;break;
                default:at=images[0]+data+next()%2048;break;
            }
            u32 how=next()%3;if(how==0)put32(at,odd[next()%14]);else if(how==1)*at=(u8)next();else put16(at,(u16)odd[next()%14]);
        }
        alarm(20);fat32_reset();if(!fat32_init()){continue;}
        mounted++;usize got=0,size=0;struct FsDirEntry e;
        for(usize i=0;i<40&&fat32_list_dir("/",i,&e)>0;i++){}
        for(usize i=0;i<40&&fat32_list_dir("/dir",i,&e)>0;i++){}
        (void)fat32_get_file_size("/dir/A long file name.txt",&size);(void)fat32_read_file("/dir/A long file name.txt",out,sizeof(out),&got);
        assert(got<=sizeof(out));
        (void)fat32_append_file("/small.txt",big,3000);(void)fat32_rename("/small.txt","/dir/An other long name.txt");
        (void)fat32_write_file("/new.txt",big,700);(void)fat32_delete_file("/dir/A long file name.txt");(void)fat32_mkdir("/dir/deeper");(void)fat32_rmdir("/dir");
    }
    alarm(0);printf("PASS %u damaged FAT32 volumes, %u of them still mounted\n",rounds-first,mounted);free(clean);free(images[0]);return 0;
}
