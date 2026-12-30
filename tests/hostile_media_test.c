/* Pictures and videos from the web that lie about their sizes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser_image.h"
#include "../src/files/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB/mp4.c"
#define MOST (48UL*1024*1024)
static void* take(usize n){void* p=n>MOST?0:malloc(n);if(p)memset(p,0xa5,n);return p;}
static void give(void* p){free(p);}
static void pause_(void){}
static struct KernelApi api;
static u32 seed=1;
static u32 next(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
static void le(u8* p,u32 v,int n){while(n--){*p++=(u8)v;v>>=8;}}
static void be(u8* p,u32 v){p[0]=(u8)(v>>24);p[1]=(u8)(v>>16);p[2]=(u8)(v>>8);p[3]=(u8)v;}

static int picture(const u8* file,usize n,int animation){
    u8* copy=malloc(n);memcpy(copy,file,n);struct BrowserBitmap b;struct BrowserAnimation a;
    memset(&b,0,sizeof(b));memset(&a,0,sizeof(a));int rc;
    if(animation){rc=browser_gif_decode_animation(&api,copy,n,&a);if(!rc)browser_animation_destroy(&api,&a);}
    else{rc=browser_image_decode(&api,copy,n,&b);if(!rc)browser_bitmap_destroy(&api,&b);}
    free(copy);return rc;
}
/* One icon of 8x8 with a palette of `colors`, whose pixels all have the number `index`. */
static usize icon(u8* p,u32 colors,u8 index){
    usize n=22+40+colors*4+64+32;memset(p,0,n);p[2]=1;p[4]=1;p[6]=p[7]=8;le(p+14,(u32)(n-22),4);le(p+18,22,4);
    u8* d=p+22;le(d,40,4);le(d+4,8,4);le(d+8,16,4);le(d+12,1,2);le(d+14,8,2);le(d+32,colors,4);
    memset(d+40+colors*4,index,64);return n;
}
static void box(u8* p,u32 n,const char* type){be(p,n);memcpy(p+4,type,4);}
static struct Mp4Track track_with(u8** keep,const char* table,u32 count,usize n){
    struct Mp4Track t;memset(&t,0,sizeof(t));u8* p=calloc(1,n);*keep=p;
    if(!strcmp(table,"stsz")){be(p+8,count);t.stsz=p;t.stsz_size=n;}
    else{be(p+4,count);
        if(!strcmp(table,"stts")){t.stts=p;t.stts_size=n;}
        if(!strcmp(table,"stss")){t.stss=p;t.stss_size=n;}
        if(!strcmp(table,"stco")){t.stco=p;t.stco_size=n;}
        if(!strcmp(table,"co64")){t.co64=p;t.co64_size=n;}
        if(!strcmp(table,"stsc")){t.stsc=p;t.stsc_size=n;}}
    return t;
}
static int say(const char* what,int bad){printf("%s %s\n",bad?"FAIL accepted:":"PASS refused:",what);return bad;}
static void video(const u8* file,usize n){
    u8* copy=malloc(n);memcpy(copy,file,n);struct Mp4VideoInfo v;struct Mp4AudioInfo a;struct Mp4VideoSample vs;struct Mp4AudioSample as;usize size;
    u8 out[512];
    (void)mp4_get_video_info_impl(copy,n,&v);(void)mp4_get_audio_info_impl(copy,n,&a);
    if(!mp4_get_avc_config_impl(copy,n,0,0,&size)&&size<=sizeof(out))(void)mp4_get_avc_config_impl(copy,n,out,sizeof(out),&size);
    (void)mp4_get_audio_config_impl(copy,n,out,sizeof(out),&size);
    u32 at[]={0,1,7,0x3fffffff,0xfffffffe};
    for(unsigned i=0;i<5;i++){(void)mp4_get_video_sample_impl(copy,n,at[i],&vs);(void)mp4_get_audio_sample_impl(copy,n,at[i],&as);}
    free(copy);
}
static usize small_video(u8* p){
    /* ftyp, moov(trak(tkhd,mdia(mdhd,hdlr,minf(stbl(stsd(avc1(avcC)),stts,stsz,stsc,stco,stss))))) */
    u8* q=p;memset(p,0,2048);box(q,16,"ftyp");q+=16;u8* moov=q;q+=8;u8* trak=q;q+=8;
    box(q,92,"tkhd");be(q+20,1);q+=92;u8* mdia=q;q+=8;box(q,32,"mdhd");be(q+20,1000);be(q+24,9);q+=32;box(q,33,"hdlr");memcpy(q+16,"vide",4);q+=33;
    u8* minf=q;q+=8;u8* stbl=q;q+=8;
    box(q,16+86+19,"stsd");be(q+12,1);box(q+16,86+19,"avc1");box(q+16+86,19,"avcC");memcpy(q+16+94,"\1\x64\0\x28\xff\xe1\0\1\x67\1\0",11);q+=121;
    box(q,24,"stts");be(q+12,1);be(q+16,3);be(q+20,3);q+=24;box(q,32,"stsz");be(q+16,3);be(q+20,5);be(q+24,6);be(q+28,7);q+=32;
    box(q,28,"stsc");be(q+12,1);be(q+16,1);be(q+20,3);be(q+24,1);q+=28;box(q,20,"stco");be(q+12,1);be(q+16,0);q+=20;
    box(q,20,"stss");be(q+12,1);be(q+16,1);q+=20;
    box(stbl,(u32)(q-stbl),"stbl");box(minf,(u32)(q-minf),"minf");box(mdia,(u32)(q-mdia),"mdia");box(trak,(u32)(q-trak),"trak");box(moov,(u32)(q-moov),"moov");
    return (usize)(q-p);
}
int main(int argc,char** argv){
    static u8 p[4*1024*1024],work[4*1024*1024];int which=argc>1?atoi(argv[1]):0;u8* keep=0;u32 a=0,b=0;struct Mp4Track t;
    api.mem_alloc=take;api.mem_free=give;api.yield=pause_;
    switch(which){
    case 0:{
        int bad=picture(p,icon(p,2,1),0)!=0;struct Mp4VideoInfo v;struct Mp4VideoSample s;usize n=small_video(p);
        bad|=mp4_get_video_info_impl(p,n,&v)||v.sample_count!=3||mp4_get_video_sample_impl(p,n,2,&s)||s.offset!=11||s.size!=7;
        puts(bad?"FAIL a good picture or video is refused":"PASS a good icon and a good video are read");return bad;}
    case 1:return say("an icon with colors outside of its palette",!picture(p,icon(p,2,255),0));
    case 2:{usize n=icon(p,2,1);le(p+14,0x840,4);le(p+18,0xfffff800,4);return say("an icon whose place wraps around",!picture(p,n,0));}
    case 3:t=track_with(&keep,"stsz",0x40000000,64);a=sample_size_at(&t,0x3ffffff0,&b);free(keep);return say("stsz with 0x40000000 samples",a);
    case 4:t=track_with(&keep,"stts",0x20000000,64);a=sample_timing_at(&t,5,&a,&b);free(keep);return say("stts with 0x20000000 entries",a);
    case 5:t=track_with(&keep,"stss",0x40000000,64);a=sample_is_keyframe(&t,5);free(keep);return say("stss with 0x40000000 entries",a);
    case 6:t=track_with(&keep,"stco",0x40000000,64);a=chunk_offset_at(&t,0x3ffffff0,&a,&b);free(keep);return say("stco with 0x40000000 chunks",a);
    case 7:t=track_with(&keep,"co64",0x20000000,64);a=chunk_offset_at(&t,0x1ffffff0,&a,&b);free(keep);return say("co64 with 0x20000000 chunks",a);
    case 8:{u8* chunks;struct Mp4Track c=track_with(&chunks,"stco",1,64);t=track_with(&keep,"stsc",0x15555556,64);
        t.stco=c.stco;t.stco_size=c.stco_size;a=locate_sample(&t,0,&a,&b);free(keep);free(chunks);return say("stsc with 0x15555556 entries",a);}
    }
    /* 9: ROUNDS SEED FILE...: damaged copies. */
    u32 rounds=(u32)atoi(argv[2]);usize count=0,taken=0;seed=(u32)atoi(argv[3])|1;
    for(int f=2;f<argc;f++){
        usize n;int movie=0;
        if(f==2){n=small_video(p);movie=1;}else if(f==3)n=icon(p,16,3);
        else{FILE* in=fopen(argv[f],"rb");if(!in)return 2;n=fread(p,1,sizeof(p),in);fclose(in);}
        for(u32 i=0;i<rounds;i++){
            memcpy(work,p,n);u32 edits=1+next()%5;usize used=n;
            while(edits--){
                usize at=(next()&1)?next()%(n<128?n:128):next()%n;static const u32 odd[]={0,1,2,0x7f,0xff,0x7fff,0xffff,0x3fffffff,0x40000000,0x7fffffff,0x80000000,0xffffffff,0xfffffff0,0x20000000};
                u32 v=odd[next()%14];u32 how=next()%4;
                if(how==0&&at+4<=n)le(work+at,v,4);else if(how==1&&at+4<=n)be(work+at,v);else work[at]^=(u8)(1U<<(next()&7));
            }
            if(!(next()&15))used=1+next()%n;
            if(movie)video(work,used);else{taken+=!picture(work,used,0);if(!memcmp(work,"GIF",3))(void)picture(work,used,1);}
            count++;
        }
    }
    printf("PASS %lu damaged files, %lu pictures still read\n",(unsigned long)count,(unsigned long)taken);return 0;
}
