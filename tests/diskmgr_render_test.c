#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define app_main diskmgr_entry
#include "../src/files/SDOS/GUI/APPS/DISKMGR.BIN/main.c"
#undef app_main

static u8 gui_font[2048];
static const void* font_data(int kind,usize* size){(void)kind;*size=sizeof(gui_font);return gui_font;}
static int control(u32 op,void* data,usize size){(void)data;(void)size;assert(op==STORAGE_PARTITIONS);return STORAGE_END;}
static void picture(const char* path,const char* more,const u8* pixels,int width,int height){
    char name[300];snprintf(name,sizeof(name),"%s%s",path,more);
    FILE* f=fopen(name,"wb");assert(f);fprintf(f,"P6\n%d %d\n255\n",width,height);
    for(int i=0;i<width*height;i++){unsigned v=pixels[i];unsigned char rgb[3];
        if(v>=16&&v<232){unsigned q=v-16;rgb[0]=(unsigned char)((q/36)*51);rgb[1]=(unsigned char)(((q/6)%6)*51);rgb[2]=(unsigned char)((q%6)*51);}
        else {rgb[0]=rgb[1]=rgb[2]=(unsigned char)(v>=232?8+(v-232)*10:v*16);}
        assert(fwrite(rgb,1,3,f)==3);
    }fclose(f);
}
int main(int argc,char** argv){
    FILE* font=fopen("src/static_files/SDOS/FONTS/GUI.FNT","rb");assert(font);
    assert(fread(gui_font,1,sizeof(gui_font),font)==sizeof(gui_font));fclose(font);
    struct KernelApi api={.font_get_data=font_data,.storage_control=control};
    const int sizes[][2]={{320,280},{640,480},{1024,768}};
    for(unsigned k=0;k<sizeof(sizes)/sizeof(*sizes);k++){
        int width=sizes[k][0],height=sizes[k][1];usize bytes=(usize)width*height;
        u8* pixels=calloc(bytes+32,1);assert(pixels);memset(pixels+bytes,0xa5,32);
        struct GuiCanvas c={.api=&api,.fb=pixels,.view_w=width,.view_h=height,.screen_w=width,.screen_h=height,.use_backbuffer=1,.managed=1};
        for(u32 kind=STORAGE_DISKS;kind<=STORAGE_VOLUMES;kind++){
            diskmgr_begin(&manager,kind,0);manager.loading=0;manager.count=3;manager.status="Ready";
            for(u32 i=0;i<3;i++){
                if(kind==STORAGE_DISKS){manager.rows[i].info.disk=(struct StorageDiskInfo){.id=i,.disk_class=STORAGE_REMOVABLE,.medium=STORAGE_MEDIUM_USB,.flags=STORAGE_CAPACITY_KNOWN|STORAGE_READ_ONLY,.sectors=0x40000000ULL};strcpy(manager.rows[i].info.disk.name,"USB storage");strcpy(manager.rows[i].info.disk.driver,"USB.LIB");strcpy(manager.rows[i].info.disk.table,"GPT");}
                if(kind==STORAGE_PARTITIONS){manager.rows[i].info.disk=(struct StorageDiskInfo){.id=i,.flags=STORAGE_CAPACITY_KNOWN,.native_sector_bytes=512,.sectors=2000000};strcpy(manager.rows[i].info.disk.name,"USB disk");strcpy(manager.rows[i].info.disk.table,"MBR");}
                if(kind==STORAGE_VOLUMES){manager.rows[i].info.volume=(struct StorageVolumeInfo){.id=30+i,.disk_id=1,.sectors=1000000};strcpy(manager.rows[i].info.volume.label,"Portable data");strcpy(manager.rows[i].info.volume.mount_path,"/mnt/data");strcpy(manager.rows[i].info.volume.filesystem,"FAT32");}
            }
            manager.space_status=STORAGE_OK;manager.space=(struct StorageSpaceRequest){.total_bytes=1024ULL*1024*1024,.used_bytes=256ULL*1024*1024,.free_bytes=768ULL*1024*1024};
            if(kind==STORAGE_PARTITIONS){
                manager.overview_loading=0;
                manager.layout.count=2;
                manager.layout.parts[0]=(struct StoragePartitionInfo){.number=2,.first_sector=1000000,.sectors=500000};
                manager.layout.parts[1]=(struct StoragePartitionInfo){.number=1,.first_sector=2048,.sectors=600000};
                assert(!disklayout_build(&manager.layout,&manager.rows[0].info.disk));
                disklayout_select(&manager.layout,2);
                manager.overview_count=2;
                for(u32 i=0;i<2;i++)manager.overview[i]=manager.layout.parts[i];
            }
            int w=gui_min_int(width-8,624),h=gui_min_int(height-8,448),visible=(h-214)/24;if(visible<1)visible=1;
            if(kind==STORAGE_PARTITIONS)visible=disk_rows(h);
            draw(&c,4,4,w,h,0,visible);
            for(usize i=0;i<32;i++)assert(pixels[bytes+i]==0xa5);
            if(argc>1&&width==640&&kind==STORAGE_PARTITIONS){
                picture(argv[1],"",pixels,width,height);
            }
            if(kind==STORAGE_PARTITIONS){
                int rx=4+split_width(w)+8,rw=w-split_width(w)-16;
                int gap=(int)disklayout_pixel(800000,2000000,(u32)rw);
                assert(partition_pointer(rx+gap,4+46+20,4,4,w,h,0,visible,1,100));
                assert(manager.menu_open&&manager.layout.extents[manager.layout.selected].partition==DISKMGR_FREE);
                assert(manager.menu_x>=12&&manager.menu_x+160<=4+w);
                draw(&c,4,4,w,h,0,visible);
                manager.menu_open=0;disklayout_select(&manager.layout,1);int list[MENU_MOST];assert(menu_entries(list)==5&&list[0]==MENU_PLACE);
                /* Moving: the dialog, the warning over the whole window, and how far it is. */
                open_menu(4+w,4+h,4,4,w,h);menu_choose(&api,0);assert(manager.create_open==2&&!manager.confirm_operation);
                const char* name=width==640?"-640":"-320";char more[40];
                strcpy(manager.layout.last,"300");draw(&c,4,4,w,h,0,visible);
                if(argc>1&&width<1024){snprintf(more,sizeof(more),"%s-place",name);picture(argv[1],more,pixels,width,height);}
                create_next();assert(!manager.create_open&&manager.confirm_operation==STORAGE_PARTITION_PLACE&&manager.confirm_last-manager.confirm_first+1==300*2048);
                draw(&c,4,4,w,h,0,visible);if(argc>1&&width<1024){snprintf(more,sizeof(more),"%s-warning",name);picture(argv[1],more,pixels,width,height);}
                manager.confirm_operation=manager.confirm_id=0;manager.moving=1;manager.job.now.index=42;strcpy(manager.job.now.info.partition.label,"Moving files to the front");
                draw(&c,4,4,w,h,0,visible);if(argc>1&&width<1024){snprintf(more,sizeof(more),"%s-moving",name);picture(argv[1],more,pixels,width,height);}
                manager.moving=0;
                for(int at=1;at<5;at++){
                    open_menu(4+w,4+h,4,4,w,h);assert(manager.menu_open&&manager.menu_y+5*MENU_ROW<=4+h);draw(&c,4,4,w,h,0,visible);
                    menu_choose(&api,at);assert(!manager.menu_open&&manager.confirm_operation);draw(&c,4,4,w,h,0,visible);manager.confirm_operation=manager.confirm_id=0;
                }
                disklayout_select(&manager.layout,2);
                begin_create();assert(manager.create_open&&manager.editing==2&&!manager.menu_open);
                draw(&c,4,4,w,h,0,visible);
                assert(!diskmgr_prepare(&manager,STORAGE_PARTITION_CREATE));
                draw(&c,4,4,w,h,0,visible);
                for(usize i=0;i<32;i++)assert(pixels[bytes+i]==0xa5);
            }
        }
        free(pixels);
    }
    puts("PASS DISKMGR render bounds: 320x280, 640x480, 1024x768; disk strips, right-click gap/create dialog, all tabs");return 0;
}
