/* Many symbolic links: made, deleted, followed and listed at random, against a model, and again after
   everything was read from the drive anew. Needs the image of volume_test.sh. */
#define main existing_volume_test_main
#include "volume_test.c"
#undef main
#include <time.h>
enum { FOLDERS=12, NAMES=100, MANY=1500 };
static int there[FOLDERS][NAMES];       /* 0: nothing, else the number of the target file + 1 */
static int links;
static void folder_of(int f,char* p){if(f<6)sprintf(p,"/data/lt/d%d",f);else sprintf(p,"/data/lt/d%d/Sub Folder",f-6);}
static void path_of(int f,int n,char* p){folder_of(f,p);sprintf(p+strlen(p),"/lib%d.so.%d",n,n*7);}
static void check_one(int f,int n){
    char p[256],t[256],want[64];usize size=0,got=0;char data[64]={0};path_of(f,n,p);
    if(!there[f][n]){assert(volume_readlink(p,t,sizeof(t))<0);assert(!fat32_is_file(p));return;}
    assert(!volume_readlink(p,t,sizeof(t)));sprintf(want,"/data/lt/t%d",there[f][n]-1);assert(!strcmp(t,want));
    if(n&1)for(char* c=p+6;*c;c++)if(*c>='a'&&*c<='z')*c-=32;     /* names do not depend on case */
    assert(!fat32_get_file_size(p,&size)&&size==(usize)there[f][n]);
    assert(!fat32_read_file(p,data,sizeof(data),&got)&&got==size&&data[0]=='a'+there[f][n]-1);
}
static void check_list(int f){
    char p[256];folder_of(f,p);struct FsDirEntry e;int found=0,want=0;
    for(usize i=0;fat32_list_dir(p,i,&e)>0;i++){int a,b;if(sscanf(e.name,"lib%d.so.%d",&a,&b)!=2)continue;assert(b==a*7&&there[f][a]&&!e.is_directory&&e.size==(usize)there[f][a]);found++;}
    for(int n=0;n<NAMES;n++)want+=there[f][n]!=0;
    assert(found==want);
}
static void check_all(void){for(int f=0;f<FOLDERS;f++){for(int n=0;n<NAMES;n++)check_one(f,n);check_list(f);}}
static void make(int f,int n,int target){
    char p[256],t[64];path_of(f,n,p);sprintf(t,"/data/lt/t%d",target);int rc=volume_symlink(t,p);
    if(there[f][n])assert(rc<0);else {assert(!rc);there[f][n]=target+1;links++;}
}
int main(int argc,char** argv) {
    assert(argc==2);FILE* input=fopen(argv[1],"rb");assert(input);assert(!fseek(input,0,SEEK_END));
    long size=ftell(input);assert(size>0);image_size=(usize)size;rewind(input);image=malloc(image_size);
    assert(image&&fread(image,1,image_size,input)==image_size);fclose(input);
    ids[0]=ids[1]=1;live[0]=live[1]=1;
    assert(fat32_init()&&fat32_get_mount_count()==2);assert(!volume_init()&&!users_init());
    struct UserRequest request={0};strcpy(request.name,"root");(void)request;
    users_fs_internal(1);
    assert(!fat32_mkdir("/data/lt"));char p[256],t[256];
    for(int f=0;f<FOLDERS;f++){folder_of(f,p);assert(!fat32_mkdir(p));}
    for(int i=0;i<20;i++){char data[32];memset(data,'a'+i,sizeof(data));sprintf(p,"/data/lt/t%d",i);assert(!fat32_write_file(p,data,(usize)i+1));}
    users_fs_internal(-1);
    srand(7);
    for(int k=0;k<4000;k++){
        int f=rand()%FOLDERS,n=rand()%NAMES;path_of(f,n,p);
        switch(rand()%8){
        case 0:case 1:case 2:make(f,n,rand()%20);break;
        case 3:{int rc=volume_delete_link(p);assert(rc==(there[f][n]?1:0));if(there[f][n]){there[f][n]=0;links--;}break;}
        case 4:if(!(rand()%30))volume_note_write("/data/__sdos_vol__/links/x");break;
        case 5:if(!(rand()%20))check_list(f);break;
        default:check_one(f,n);
        }
    }
    check_all();volume_note_write("/data/__sdos_vol__/links/x");check_all();
    /* Links to folders, links behind links, the shortest one first, and circles. */
    assert(!volume_symlink("d0","/data/lt/also")&&!volume_symlink("also","/data/lt/again")&&!volume_symlink("../t3","/data/lt/again/up"));
    for(int round=0;round<2;round++){
        assert(!volume_resolve("/data/lt/again/up",t,sizeof(t),1)&&!strcasecmp(t,"/data/lt/t3"));
        assert(!volume_resolve("/data/lt/again/up",t,sizeof(t),0)&&!strcasecmp(t,"/data/lt/d0/up"));
        assert(!volume_resolve("/data/lt/alsonot",t,sizeof(t),1)&&!strcasecmp(t,"/data/lt/alsonot"));
        assert(!volume_resolve("/data/lt/again",t,sizeof(t),0)&&!strcasecmp(t,"/data/lt/again"));
        assert(fat32_is_dir("/data/lt/again")&&fat32_is_file("/data/lt/d0/up"));
        if(!round)assert(!volume_symlink("loop2","/data/lt/loop1")&&!volume_symlink("loop1","/data/lt/loop2"));
        assert(volume_resolve("/data/lt/loop1",t,sizeof(t),1)<0);
        volume_note_write("/data/__sdos_vol__/links/x");
    }
    /* More than the 1024 of earlier versions, and quickly. */
    clock_t begin=clock();int more=0;
    for(int i=0;links<MANY;i++){sprintf(p,"/data/lt/d5/many-%d",i);assert(!volume_symlink("../t1",p));links++;more++;}
    double each=(double)(clock()-begin)/CLOCKS_PER_SEC/more*1000;
    volume_note_write("/data/__sdos_vol__/links/x");begin=clock();assert(fat32_is_file("/data/lt/d5/many-0"));
    double all=(double)(clock()-begin)/CLOCKS_PER_SEC;
    for(int i=0;i<more;i+=37){sprintf(p,"/data/lt/d5/many-%d",i);assert(!volume_readlink(p,t,sizeof(t))&&!strcmp(t,"../t1")&&volume_delete_link(p)==1&&volume_readlink(p,t,sizeof(t))<0);}
    printf("PASS links: %d of them, %.2f ms to make one, %.2f s to read all\n",links,each,all);
    free(image);return 0;
}
