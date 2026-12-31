#include "h264enc.h"
#include "h264_tables.h"

typedef short s16;
struct Bits {u8* data;u32 at,room,acc;int count,full;};
struct H264Enc {
    struct EncMemory memory;
    int width,height,mbw,mbh,frame,idr;
    u32* before;                    /* the last picture as it came */
    u8 *source[3],*recon[3];        /* Y, U, V of whole macroblocks */
    u8 *count[3];                   /* coefficients of every 4x4 block */
    u8* quality;                    /* the qp each macroblock was coded with */
    u8 *raw,*out;u32 room;
    u8 sps[64],pps[16];int sps_size,pps_size;
    int qp,qpc;
};
static const u8 zigzag[16]={0,1,4,8,5,2,3,6,9,12,13,10,7,11,14,15};
static const u8 chroma_qp[22]={29,30,31,32,32,33,34,34,35,35,36,36,37,37,37,38,38,38,39,39,39,39};
static const u16 forward_scale[6][3]={{13107,5243,8066},{11916,4660,7490},{10082,4194,6554},{9362,3647,5825},{8192,3355,5243},{7282,2893,4559}};
static const u8 back_scale[6][3]={{10,16,13},{11,18,14},{13,20,16},{14,23,18},{16,25,20},{18,29,23}};
static const u8 place[16]={0,2,0,2,2,1,2,1,0,2,0,2,2,1,2,1};
static const u8 inter_pattern[48]={0,16,1,2,4,8,32,3,5,10,12,15,47,7,11,13,14,6,9,31,35,37,42,44,33,34,36,40,39,43,45,46,17,18,20,24,19,21,26,28,23,27,29,30,22,25,38,41};

static void put(struct Bits* b,u32 value,int bits) {
    while(bits>16){bits-=16;put(b,value>>bits&0xffffU,16);}
    if(!bits)return;
    b->acc=b->acc<<bits|(value&((1U<<bits)-1U));b->count+=bits;
    while(b->count>=8) {
        b->count-=8;
        if(b->at<b->room)b->data[b->at++]=(u8)(b->acc>>b->count);else b->full=1;
    }
}
static void put_ue(struct Bits* b,u32 v) {
    int n=0;v++;while(v>>(n+1))n++;
    put(b,0,n);put(b,v,n+1);
}
static void put_se(struct Bits* b,int v){put_ue(b,v>0?(u32)(2*v-1):(u32)(-2*v));}
static void put_end(struct Bits* b){put(b,1,1);if(b->count)put(b,0,8-b->count);}

/* Bytes that would look like the start of a unit get a 3 between them. */
static u32 escape(u8* out,const u8* in,u32 size) {
    u32 n=0;int zeros=0;
    for(u32 i=0;i<size;i++) {
        if(zeros==2&&in[i]<=3){out[n++]=3;zeros=0;}
        zeros=in[i]?0:zeros+1;out[n++]=in[i];
    }
    return n;
}
static void parameter_sets(struct H264Enc* e,int fps) {
    u8 raw[64];struct Bits b={raw,0,sizeof(raw),0,0,0};
    u32 blocks=(u32)(e->mbw*e->mbh),speed=blocks*(u32)fps;
    int level=blocks<=1620&&speed<=40500?30:blocks<=3600&&speed<=108000?31:blocks<=8192&&speed<=245760?40:51;
    put(&b,0x67,8);put(&b,66,8);put(&b,0xC0,8);put(&b,(u32)level,8);
    put_ue(&b,0);put_ue(&b,12);put_ue(&b,2);put_ue(&b,1);put(&b,0,1);   /* 16 bit frame numbers, shown as coded */
    put_ue(&b,(u32)e->mbw-1);put_ue(&b,(u32)e->mbh-1);put(&b,3,2);
    int right=(e->mbw*16-e->width)/2,bottom=(e->mbh*16-e->height)/2;
    put(&b,right||bottom,1);
    if(right||bottom){put_ue(&b,0);put_ue(&b,(u32)right);put_ue(&b,0);put_ue(&b,(u32)bottom);}
    put(&b,1,1);                                                       /* how it is shown */
    put(&b,0,2);put(&b,1,1);put(&b,5,3);put(&b,0,1);put(&b,1,1);put(&b,1,8);put(&b,1,8);put(&b,1,8);put(&b,0,1);   /* BT.709 */
    put(&b,1,1);put(&b,1,32);put(&b,(u32)fps*2U,32);put(&b,1,1);
    put(&b,0,3);put(&b,1,1);put(&b,1,1);put_ue(&b,0);put_ue(&b,0);put_ue(&b,10);put_ue(&b,10);put_ue(&b,0);put_ue(&b,1);
    put_end(&b);e->sps_size=(int)escape(e->sps,raw,b.at);
    b=(struct Bits){raw,0,sizeof(raw),0,0,0};
    put(&b,0x68,8);put_ue(&b,0);put_ue(&b,0);put(&b,0,2);put_ue(&b,0);put_ue(&b,0);put_ue(&b,0);put(&b,0,3);
    put_se(&b,0);put_se(&b,0);put_se(&b,0);put(&b,4,3);                 /* the slices say: no deblocking */
    put_end(&b);e->pps_size=(int)escape(e->pps,raw,b.at);
}
struct H264Enc* h264enc_open(const struct EncMemory* memory,int width,int height,int fps) {
    if(width<16||height<16||width>1920||height>1088||(width|height)&1||fps<1||fps>60)return 0;
    struct H264Enc* e=memory->get(sizeof(*e));if(!e)return 0;
    for(usize i=0;i<sizeof(*e);i++)((u8*)e)[i]=0;
    e->memory=*memory;e->width=width;e->height=height;e->mbw=(width+15)/16;e->mbh=(height+15)/16;
    usize blocks=(usize)e->mbw*e->mbh;
    e->room=(u32)blocks*400U+4096U;
    int ok=(e->before=memory->get((usize)width*height*4))!=0&&(e->quality=memory->get(blocks))!=0&&
        (e->raw=memory->get(e->room))!=0&&(e->out=memory->get(e->room+e->room/2+8))!=0;
    for(int p=0;p<3&&ok;p++) {
        usize size=blocks*(p?64:256);
        ok=(e->source[p]=memory->get(size))!=0&&(e->recon[p]=memory->get(size))!=0&&(e->count[p]=memory->get(blocks*(p?4:16)))!=0;
    }
    if(!ok){h264enc_close(e);return 0;}
    parameter_sets(e,fps);return e;
}
void h264enc_close(struct H264Enc* e) {
    if(!e)return;
    void (*release)(void*)=e->memory.free;
    if(e->before)release(e->before);
    if(e->quality)release(e->quality);
    if(e->raw)release(e->raw);
    if(e->out)release(e->out);
    for(int p=0;p<3;p++) {
        if(e->source[p])release(e->source[p]);
        if(e->recon[p])release(e->recon[p]);
        if(e->count[p])release(e->count[p]);
    }
    release(e);
}
int h264enc_sps(const struct H264Enc* e,const u8** data){*data=e->sps;return e->sps_size;}
int h264enc_pps(const struct H264Enc* e,const u8** data){*data=e->pps;return e->pps_size;}

/* 1: something in this macroblock is not as before. Then its colours are converted (BT.709). */
static int take_block(struct H264Enc* e,const u32* pixels,int stride,int mx,int my,int all) {
    int x0=mx*16,y0=my*16,w=e->width-x0<16?e->width-x0:16,h=e->height-y0<16?e->height-y0:16,changed=all;
    for(int y=0;y<h;y++) {
        const u32* in=pixels+(usize)(y0+y)*stride+x0;u32* old=e->before+(usize)(y0+y)*e->width+x0;u32 differ=0;
        for(int x=0;x<w;x++)differ|=(in[x]^old[x])&0xffffffU;
        if(differ||all){changed=1;for(int x=0;x<w;x++)old[x]=in[x];}
    }
    if(!changed)return 0;
    int line=e->mbw*16;
    for(int y=0;y<16;y+=2) {
        const u32* a=e->before+(usize)(y0+(y<h?y:h-1))*e->width+x0;const u32* b=e->before+(usize)(y0+(y+1<h?y+1:h-1))*e->width+x0;
        u8* l0=e->source[0]+(usize)(y0+y)*line+x0;u8* l1=l0+line;
        u8* cu=e->source[1]+(usize)(y0+y)/2*(line/2)+x0/2;u8* cv=e->source[2]+(usize)(y0+y)/2*(line/2)+x0/2;
        for(int x=0;x<16;x+=2) {
            int x1=x<w?x:w-1,x2=x+1<w?x+1:w-1;u32 p[4]={a[x1],a[x2],b[x1],b[x2]};int r=0,g=0,bl=0,luma[4];
            for(int i=0;i<4;i++) {
                int pr=p[i]>>16&255,pg=p[i]>>8&255,pb=p[i]&255;r+=pr;g+=pg;bl+=pb;
                luma[i]=(pr*11966+pg*40254+pb*4064+(16<<16)+32768)>>16;
            }
            l0[x]=(u8)luma[0];l0[x+1]=(u8)luma[1];l1[x]=(u8)luma[2];l1[x+1]=(u8)luma[3];
            cu[x/2]=(u8)((-r*6596-g*22189+bl*28785+(128<<18)+131072)>>18);
            cv[x/2]=(u8)((r*28785-g*26145-bl*2640+(128<<18)+131072)>>18);
        }
    }
    return 1;
}
static void transform(const u8* s,int line,const u8* p,int pline,int* d) {
    int t[16];
    for(int i=0;i<4;i++) {
        int a=s[i*line]-p[i*pline],b=s[i*line+1]-p[i*pline+1],c=s[i*line+2]-p[i*pline+2],e=s[i*line+3]-p[i*pline+3];
        int s0=a+e,s1=b+c,d0=a-e,d1=b-c;t[i*4]=s0+s1;t[i*4+1]=2*d0+d1;t[i*4+2]=s0-s1;t[i*4+3]=d0-2*d1;
    }
    for(int i=0;i<4;i++) {
        int s0=t[i]+t[12+i],s1=t[4+i]+t[8+i],d0=t[i]-t[12+i],d1=t[4+i]-t[8+i];
        d[i]=s0+s1;d[4+i]=2*d0+d1;d[8+i]=s0-s1;d[12+i]=d0-2*d1;
    }
}
static u8 clip(int v){return v<0?0:v>255?255:(u8)v;}
static void rebuild(u8* r,int line,const u8* p,int pline,const int* c) {
    int t[16];
    for(int i=0;i<4;i++) {
        int a=c[i*4]+c[i*4+2],b=c[i*4]-c[i*4+2],d=(c[i*4+1]>>1)-c[i*4+3],e=c[i*4+1]+(c[i*4+3]>>1);
        t[i*4]=a+e;t[i*4+1]=b+d;t[i*4+2]=b-d;t[i*4+3]=a-e;
    }
    for(int i=0;i<4;i++) {
        int a=t[i]+t[8+i],b=t[i]-t[8+i],d=(t[4+i]>>1)-t[12+i],e=t[4+i]+(t[12+i]>>1);
        r[i]=clip(p[i]+((a+e+32)>>6));r[line+i]=clip(p[pline+i]+((b+d+32)>>6));
        r[2*line+i]=clip(p[2*pline+i]+((b-d+32)>>6));r[3*line+i]=clip(p[3*pline+i]+((a-e+32)>>6));
    }
}
/* d (transformed) becomes levels in zigzag order; d itself what the decoder gets back. first=1: without DC. */
static int quantize(int* d,s16* level,int first,int qp,int intra) {
    int shift=15+qp/6,round=(1<<shift)/(intra?3:6),any=0;const u16* f=forward_scale[qp%6];const u8* v=back_scale[qp%6];
    for(int i=first;i<16;i++) {
        int at=zigzag[i],k=place[at],value=d[at],size=value<0?-value:value;
        int l=(int)(((u32)size*f[k]+(u32)round)>>shift);
        if(value<0)l=-l;
        level[i-first]=(s16)l;any|=l;d[at]=l*v[k]*(1<<(qp/6));
    }
    return any!=0;
}
static int write_block(struct Bits* b,const s16* level,int max,int context) {
    int value[16],run[16],total=0,zeros=0,gap=0,ones=0;
    for(int i=0;i<max;i++)if(level[i]){value[total]=level[i];run[total++]=gap;zeros+=gap;gap=0;}else gap++;
    for(int i=total-1;i>=0&&ones<3&&(value[i]==1||value[i]==-1);i--)ones++;
    if(context<0)put(b,chroma_dc_coeff_token_bits[4*total+ones],chroma_dc_coeff_token_len[4*total+ones]);
    else{int t=context<2?0:context<4?1:context<8?2:3;put(b,coeff_token_bits[t][4*total+ones],coeff_token_len[t][4*total+ones]);}
    if(!total)return 0;
    for(int i=0;i<ones;i++)put(b,value[total-1-i]<0,1);
    int suffix=total>10&&ones<3;
    for(int i=total-1-ones;i>=0;i--) {
        int v=value[i],code=v>0?2*v-2:-2*v-1,size=v<0?-v:v;
        if(i==total-1-ones&&ones<3)code-=2;
        if(!suffix) {
            if(code<14)put(b,1,code+1);
            else if(code<30){put(b,1,15);put(b,(u32)code-14U,4);}
            else{put(b,1,16);put(b,(u32)code-30U,12);}
        } else if(code<15<<suffix){put(b,1,(code>>suffix)+1);put(b,(u32)code,suffix);}
        else{put(b,1,16);put(b,(u32)(code-(15<<suffix)),12);}
        if(!suffix)suffix=1;
        if(size>3<<(suffix-1)&&suffix<6)suffix++;
    }
    if(total<max) {
        if(context<0)put(b,chroma_dc_total_zeros_bits[total-1][zeros],chroma_dc_total_zeros_len[total-1][zeros]);
        else put(b,total_zeros_bits[total-1][zeros],total_zeros_len[total-1][zeros]);
    }
    for(int i=total-1;i>0&&zeros;i--) {
        int t=(zeros<7?zeros:7)-1;put(b,run_bits[t][run[i]],run_len[t][run[i]]);zeros-=run[i];
    }
    return total;
}
/* What the neighbours of a 4x4 block hold decides which table it uses. */
static int context_of(const u8* count,int line,int x,int y) {
    int left=x?count[y*line+x-1]:-1,top=y?count[(y-1)*line+x]:-1;
    return left>=0&&top>=0?(left+top+1)>>1:left>=0?left:top>=0?top:0;
}
static u32 distance(const u8* s,int line,const u8* p,int pline,int n) {
    u32 sum=0;
    for(int y=0;y<n;y++)for(int x=0;x<n;x++){int d=s[y*line+x]-p[y*pline+x];sum+=(u32)(d<0?-d:d);}
    return sum;
}
/* Prediction from the pixels around: 0 from above, 1 from the left, 2 their mean (4x4 parts of its own for colour). */
static int predict(const u8* r,int line,int n,int mode,int mx,int my,u8* p) {
    if((mode==0&&!my)||(mode==1&&!mx))return 0;
    if(mode<2){for(int y=0;y<n;y++)for(int x=0;x<n;x++)p[y*n+x]=mode?r[y*line-1]:r[x-line];return 1;}
    if(n==16) {
        int sum=0,sides=0;
        if(my){for(int x=0;x<16;x++)sum+=r[x-line];sides++;}
        if(mx){for(int y=0;y<16;y++)sum+=r[y*line-1];sides++;}
        int v=sides==2?(sum+16)>>5:sides?(sum+8)>>4:128;
        for(int i=0;i<256;i++)p[i]=(u8)v;
        return 1;
    }
    for(int by=0;by<8;by+=4)for(int bx=0;bx<8;bx+=4) {
        int top=0,left=0,v;
        if(my)for(int i=0;i<4;i++)top+=r[bx+i-line];
        if(mx)for(int i=0;i<4;i++)left+=r[(by+i)*line-1];
        int use_top=my&&!(by&&!bx&&mx),use_left=mx&&!(bx&&!by&&my);
        if(use_top&&use_left)v=(top+left+4)>>3;else if(use_top)v=(top+2)>>2;else if(use_left)v=(left+2)>>2;else v=128;
        for(int y=0;y<4;y++)for(int x=0;x<4;x++)p[(by+y)*8+bx+x]=(u8)v;
    }
    return 1;
}
static void copy_block(u8* r,int line,const u8* p,int pline,int n){for(int y=0;y<n;y++)for(int x=0;x<n;x++)r[y*line+x]=p[y*pline+x];}
static void hadamard(int* m) {
    for(int pass=0;pass<2;pass++)for(int i=0;i<4;i++) {
        int* p=pass?m+i:m+4*i,k=pass?4:1,a=p[0]+p[3*k],b=p[k]+p[2*k],c=p[0]-p[3*k],d=p[k]-p[2*k];
        p[0]=a+b;p[k]=c+d;p[2*k]=a-b;p[3*k]=c-d;
    }
}
/* One macroblock that changed. *skipped counts those before it that did not. key: no older picture exists. */
static void code_block(struct H264Enc* e,struct Bits* b,int mx,int my,int key,u32* skipped) {
    int line=e->mbw*16,cline=line/2,at=my*e->mbw+mx,qp=e->qp,qpc=e->qpc;
    u8* s=e->source[0]+(usize)my*16*line+mx*16;u8* r=e->recon[0]+(usize)my*16*line+mx*16;
    u8 guess[256],cguess[2][64],old[256];s16 level[16][16],dc[16],clevel[2][4][16],cdc[2][4];
    u32 best=0xffffffffU;int mode=2,intra=1;
    for(int m=0;m<3;m++)if(predict(r,line,16,m,mx,my,old)) {
        u32 d=distance(s,line,old,16,16);
        if(d<best){best=d;mode=m;copy_block(guess,16,old,16,16);}
    }
    if(!key){u32 d=distance(s,line,r,line,16);if(d<=best+64U){intra=0;copy_block(guess,16,r,line,16);}}
    /* Brightness. */
    int d4[16][16],means[16],pattern=0,ac=0;
    for(int i=0;i<16;i++) {
        int x=(i&1)*4+(i>>2&1)*8,y=(i>>1&1)*4+(i>>3)*8;
        transform(s+y*line+x,line,guess+y*16+x,16,d4[i]);means[y+x/4]=d4[i][0];
        if(quantize(d4[i],level[i],intra,qp,intra)){pattern|=1<<(i/4);ac=1;}
    }
    if(intra) {
        int shift=16+qp/6;u32 round=(1U<<shift)/3U;
        hadamard(means);
        for(int i=0;i<16;i++) {
            int v=means[zigzag[i]];int size=v<0?-v:v;size=(size+1)>>1;
            int l=(int)(((u32)size*forward_scale[qp%6][0]+round)>>shift);dc[i]=(s16)(v<0?-l:l);
        }
        for(int i=0;i<16;i++)means[zigzag[i]]=dc[i];
        hadamard(means);
        int scale=back_scale[qp%6][0];
        for(int i=0;i<16;i++) {
            int x=(i&1)+(i>>2&1)*2,y=(i>>1&1)+(i>>3)*2;
            d4[i][0]=qp>=12?means[y*4+x]*scale*(1<<(qp/6-2)):(means[y*4+x]*scale+(1<<(1-qp/6)))>>(2-qp/6);
        }
        pattern=ac?15:0;
    }
    /* Colour. */
    int cmode=0,cd[2][4][16],cpattern=0;u8* cs[2];u8* cr[2];
    for(int p=0;p<2;p++){cs[p]=e->source[p+1]+(usize)my*8*cline+mx*8;cr[p]=e->recon[p+1]+(usize)my*8*cline+mx*8;}
    if(intra) {
        static const u8 kind[3]={2,1,0};u32 least=0xffffffffU;     /* the stream counts them the other way */
        for(int m=0;m<3;m++) {
            u8 try_u[64],try_v[64];
            if(!predict(cr[0],cline,8,kind[m],mx,my,try_u))continue;
            predict(cr[1],cline,8,kind[m],mx,my,try_v);
            u32 d=distance(cs[0],cline,try_u,8,8)+distance(cs[1],cline,try_v,8,8);
            if(d<least){least=d;cmode=m;copy_block(cguess[0],8,try_u,8,8);copy_block(cguess[1],8,try_v,8,8);}
        }
    } else for(int p=0;p<2;p++)copy_block(cguess[p],8,cr[p],cline,8);
    for(int p=0;p<2;p++) {
        int m[4];
        for(int i=0;i<4;i++) {
            int x=(i&1)*4,y=(i>>1)*4;
            transform(cs[p]+y*cline+x,cline,cguess[p]+y*8+x,8,cd[p][i]);m[i]=cd[p][i][0];
            if(quantize(cd[p][i],clevel[p][i],1,qpc,intra))cpattern=2;
        }
        int t[4]={m[0]+m[1]+m[2]+m[3],m[0]-m[1]+m[2]-m[3],m[0]+m[1]-m[2]-m[3],m[0]-m[1]-m[2]+m[3]};
        int shift=16+qpc/6;u32 round=(1U<<shift)/(intra?3U:6U);
        for(int i=0;i<4;i++) {
            int size=t[i]<0?-t[i]:t[i],l=(int)(((u32)size*forward_scale[qpc%6][0]+round)>>shift);
            cdc[p][i]=(s16)(t[i]<0?-l:l);if(l&&!cpattern)cpattern=1;m[i]=cdc[p][i];
        }
        int f[4]={m[0]+m[1]+m[2]+m[3],m[0]-m[1]+m[2]-m[3],m[0]+m[1]-m[2]-m[3],m[0]-m[1]-m[2]+m[3]};
        for(int i=0;i<4;i++)cd[p][i][0]=(f[i]*back_scale[qpc%6][0]*(1<<(qpc/6)))>>1;
    }
    e->quality[at]=(u8)qp;
    int wide=e->mbw*4,cwide=e->mbw*2;
    if(!intra&&!pattern&&!cpattern) {       /* so little that nothing is left of it */
        for(int y=0;y<4;y++)for(int x=0;x<4;x++)e->count[0][(my*4+y)*wide+mx*4+x]=0;
        for(int p=1;p<3;p++)for(int i=0;i<4;i++)e->count[p][(my*2+(i>>1))*cwide+mx*2+(i&1)]=0;
        ++*skipped;return;
    }
    if(!key){put_ue(b,*skipped);*skipped=0;}
    if(intra) {
        put_ue(b,(u32)((key?0:5)+1+mode+4*cpattern+(ac?12:0)));put_ue(b,(u32)cmode);put_se(b,0);
        write_block(b,dc,16,context_of(e->count[0],wide,mx*4,my*4));
    } else {
        int code=0;while(inter_pattern[code]!=(pattern|cpattern<<4))code++;
        put_ue(b,0);put_se(b,0);put_se(b,0);put_ue(b,(u32)code);put_se(b,0);
    }
    for(int i=0;i<16;i++) {
        int x=(i&1)+(i>>2&1)*2,y=(i>>1&1)+(i>>3)*2,bx=mx*4+x,by=my*4+y,n=0;
        if(pattern>>(i/4)&1)n=write_block(b,level[i],intra?15:16,context_of(e->count[0],wide,bx,by));
        else if(!intra)for(int k=0;k<16;k++)d4[i][k]=0;
        e->count[0][by*wide+bx]=(u8)n;
        rebuild(r+y*4*line+x*4,line,guess+y*64+x*4,16,d4[i]);
    }
    if(cpattern)for(int p=0;p<2;p++)write_block(b,cdc[p],4,-1);
    for(int p=0;p<2;p++)for(int i=0;i<4;i++) {
        int x=i&1,y=i>>1,bx=mx*2+x,by=my*2+y,n=0;
        if(cpattern==2)n=write_block(b,clevel[p][i],15,context_of(e->count[p+1],cwide,bx,by));
        e->count[p+1][by*cwide+bx]=(u8)n;
        rebuild(cr[p]+y*4*cline+x*4,cline,cguess[p]+y*32+x*4,8,cd[p][i]);
    }
}
static void put_header(struct H264Enc* e,struct Bits* b,int key,int qp) {
    if(key)e->frame=0;
    put(b,key?0x65:0x61,8);put_ue(b,0);put_ue(b,key?7:5);put_ue(b,0);put(b,(u32)e->frame&0xffffU,16);
    if(key){put_ue(b,(u32)e->idr&1U);put(b,0,2);}else put(b,0,3);
    put_se(b,qp-26);put_ue(b,1);
}
static int finish(struct H264Enc* e,struct Bits* b,u32 skipped,int key) {
    if(!key&&skipped)put_ue(b,skipped);
    put_end(b);if(b->full)return -1;
    e->frame++;if(key)e->idr++;
    u32 n=escape(e->out+4,e->raw,b->at);
    e->out[0]=(u8)(n>>24);e->out[1]=(u8)(n>>16);e->out[2]=(u8)(n>>8);e->out[3]=(u8)n;
    return (int)n+4;
}
int h264enc_same(struct H264Enc* e,const u8** out) {
    if(!e->idr)return -1;
    struct Bits b={e->raw,0,e->room,0,0,0};
    put_header(e,&b,0,26);*out=e->out;return finish(e,&b,(u32)(e->mbw*e->mbh),0);
}
static int picture(struct H264Enc* e,const u32* pixels,int stride,int key,int qp) {
    struct Bits b={e->raw,0,e->room,0,0,0};
    e->qp=qp;e->qpc=qp<30?qp:chroma_qp[qp-30];
    put_header(e,&b,key,qp);
    u32 skipped=0;int better=e->mbw*e->mbh/16+1;    /* how many blocks may be coded again only to look better */
    for(int my=0;my<e->mbh;my++)for(int mx=0;mx<e->mbw;mx++) {
        int at=my*e->mbw+mx,todo=pixels?take_block(e,pixels,stride,mx,my,e->idr==0):0;
        if(!todo&&e->quality[at]>qp+3&&better>0){better--;todo=1;}
        if(key||todo)code_block(e,&b,mx,my,key,&skipped);
        else {
            int wide=e->mbw*4,cwide=e->mbw*2;skipped++;
            for(int y=0;y<4;y++)for(int x=0;x<4;x++)e->count[0][(my*4+y)*wide+mx*4+x]=0;
            for(int p=1;p<3;p++)for(int i=0;i<4;i++)e->count[p][(my*2+(i>>1))*cwide+mx*2+(i&1)]=0;
        }
        if(b.full)return -1;
    }
    return finish(e,&b,skipped,key);
}
int h264enc_frame(struct H264Enc* e,const u32* pixels,int stride,int key,int qp,const u8** out,int* was_key) {
    if(!e->idr){if(!pixels)return -1;key=1;}
    if(qp<H264_QP_MIN)qp=H264_QP_MIN;
    if(qp>H264_QP_MAX)qp=H264_QP_MAX;
    int n=picture(e,pixels,stride,key,qp);
    while(n<0) {                    /* too large: coarser, and whole, as half of it is done */
        if(qp==H264_QP_MAX)return -1;
        qp=qp+8<H264_QP_MAX?qp+8:H264_QP_MAX;key=1;n=picture(e,pixels,stride,1,qp);
    }
    *out=e->out;*was_key=key;return n;
}
