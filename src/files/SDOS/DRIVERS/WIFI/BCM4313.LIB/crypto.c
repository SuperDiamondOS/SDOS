/* SPDX-License-Identifier: ISC
 * WPA2 uses the existing BearSSL constant-time AES and SHA-1 primitives.
 */
#include "crypto.h"
#include "bearssl.h"
static void cp(void* d,const void* s,usize n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
void wifi_wipe(void* p,usize n){volatile u8* b=p;while(n--)*b++=0;}
int wifi_constant_equal(const void* a,const void* b,usize n){const u8* x=a,*y=b;u8 v=0;while(n--)v|=*x++^*y++;return !v;}
static int cmp(const u8* a,const u8* b,usize n){while(n--){if(*a!=*b)return *a<*b?-1:1;a++;b++;}return 0;}
void wifi_hmac_sha1(const u8* key,usize kn,const u8* data,usize n,u8 out[20]) {
    br_hmac_key_context k;br_hmac_context c;
    br_hmac_key_init(&k,&br_sha1_vtable,key,kn);br_hmac_init(&c,&k,20);
    br_hmac_update(&c,data,n);br_hmac_out(&c,out);wifi_wipe(&k,sizeof(k));wifi_wipe(&c,sizeof(c));
}
static int digit(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
int wifi_pmk(const char* password,const u8* ssid,usize sn,u8 out[32]) {
    usize pn=0;while(password[pn]&&pn<65)pn++;
    if(!sn || sn>32)return -1;
    if(pn==64){for(usize i=0;i<32;i++){int a=digit(password[i*2]),b=digit(password[i*2+1]);if(a<0||b<0){wifi_wipe(out,32);return -1;}out[i]=(u8)(a*16+b);}return 0;}
    if(pn<8||pn>63)return -1;
    u8 salt[36],u[20],acc[20];cp(salt,ssid,sn);
    for(u32 block=1;block<=2;block++) {
        salt[sn]=salt[sn+1]=salt[sn+2]=0;salt[sn+3]=(u8)block;
        wifi_hmac_sha1((const u8*)password,pn,salt,sn+4,u);cp(acc,u,20);
        for(u32 j=1;j<4096;j++){wifi_hmac_sha1((const u8*)password,pn,u,20,u);for(u32 k=0;k<20;k++)acc[k]^=u[k];}
        cp(out+(block-1)*20,acc,block==1?20:12);
    }
    wifi_wipe(salt,sizeof(salt));wifi_wipe(u,20);wifi_wipe(acc,20);return 0;
}
void wifi_ptk(const u8 pmk[32],const u8 aa[6],const u8 sa[6],const u8 an[32],const u8 sn[32],u8 out[48]) {
    static const char label[]="Pairwise key expansion";
    u8 data[100],digest[20];usize n=sizeof(label);
    cp(data,label,n);int order=cmp(aa,sa,6);cp(data+n,order<0?aa:sa,6);n+=6;cp(data+n,order<0?sa:aa,6);n+=6;
    order=cmp(an,sn,32);cp(data+n,order<0?an:sn,32);n+=32;cp(data+n,order<0?sn:an,32);n+=32;
    for(u8 i=0;i<3;i++){data[n]=i;wifi_hmac_sha1(pmk,32,data,n+1,digest);cp(out+20*i,digest,i<2?20:8);}
    wifi_wipe(data,sizeof(data));wifi_wipe(digest,20);
}
int wifi_key_wrap(const u8 key[16],const u8* in,usize n,u8* out,usize* written) {
    if(!written)return -1;
    *written=0;
    if(!key || !in || !out || n<16 || n>504 || (n&7))return -1;
    br_aes_ct_cbcenc_keys k;br_aes_ct_cbcenc_init(&k,key,16);
    u8 a[8],b[16],iv[16];usize count=n/8;
    for(u32 i=0;i<8;i++)a[i]=0xa6;
    for(usize i=n;i;i--)out[i+7]=in[i-1];
    for(u32 j=0;j<6;j++)for(usize i=1;i<=count;i++) {
        cp(b,a,8);cp(b+8,out+i*8,8);wifi_wipe(iv,16);
        br_aes_ct_cbcenc_run(&k,iv,b,16);cp(a,b,8);
        u32 t=(u32)(count*j+i);
        for(u32 x=0;x<4;x++)a[7-x]^=(u8)(t>>(8*x));
        cp(out+i*8,b+8,8);
    }
    cp(out,a,8);*written=n+8;
    wifi_wipe(&k,sizeof(k));wifi_wipe(a,8);wifi_wipe(b,16);wifi_wipe(iv,16);return 0;
}
int wifi_key_unwrap(const u8 key[16],const u8* in,usize n,u8* out,usize* written) {
    if(!written)return -1;
    *written=0;
    if(n<24 || n>512 || (n&7))return -1;
    br_aes_ct_cbcdec_keys k;br_aes_ct_cbcdec_init(&k,key,16);
    u8 a[8],b[16],iv[16];cp(a,in,8);cp(out,in+8,n-8);usize count=n/8-1;
    for(int j=5;j>=0;j--)for(usize i=count;i;i--) {
        cp(b,a,8);u32 t=(u32)(count*(usize)j+i);
        for(u32 x=0;x<4;x++)b[7-x]^=(u8)(t>>(8*x));
        cp(b+8,out+(i-1)*8,8);wifi_wipe(iv,16);br_aes_ct_cbcdec_run(&k,iv,b,16);cp(a,b,8);cp(out+(i-1)*8,b+8,8);
    }
    static const u8 magic[8]={0xa6,0xa6,0xa6,0xa6,0xa6,0xa6,0xa6,0xa6};int ok=wifi_constant_equal(a,magic,8);
    wifi_wipe(&k,sizeof(k));wifi_wipe(a,8);wifi_wipe(b,16);wifi_wipe(iv,16);
    if(!ok){wifi_wipe(out,n-8);return -1;}*written=n-8;return 0;
}
/* Infrastructure data frames only: no fragments or four-address WDS.
   Decrypted A-MSDUs require full structural/address validation by the caller. */
static int ccmp_header(const u8* f,usize n,u8 nonce[13],u8 aad[32],usize* hn,u64 pn) {
    if(n<24 || (f[0]&0x0c)!=8 || (f[1]&3)==3 || (f[1]&0x84) || (f[22]&15))return -1;
    int qos=!!(f[0]&0x80);*hn=qos?26:24;
    if(n<*hn)return -1;
    nonce[0]=qos?(f[24]&15):0;cp(nonce+1,f+10,6);
    for(u32 i=0;i<6;i++)nonce[7+i]=(u8)(pn>>(8*(5-i)));
    wifi_wipe(aad,32);aad[1]=(u8)(qos?24:22);aad[2]=f[0]&0x8f;aad[3]=(f[1]&0xc7)|0x40;
    cp(aad+4,f+4,18);aad[22]=f[22]&15;if(qos)aad[24]=f[24]&15;
    return 0;
}
static int ccmp_run(const u8 key[16],const u8 nonce[13],const u8 aad[32],
                    u8* data,usize n,u8 tag[8],int encrypt) {
    /* One key schedule per packet. BearSSL combines CTR and CBC-MAC in
       its constant-time bitsliced implementation instead of rekeying AES
       for every block. No unauthenticated plaintext leaves this function. */
    br_aes_ct_ctrcbc_keys keys;
    br_ccm_context ccm;
    br_aes_ct_ctrcbc_init(&keys,key,16);
    br_ccm_init(&ccm,&keys.vtable);
    int ok=br_ccm_reset(&ccm,nonce,13,aad[1],n,8);
    if(ok) {
        br_ccm_aad_inject(&ccm,aad+2,aad[1]);
        br_ccm_flip(&ccm);
        br_ccm_run(&ccm,encrypt,data,n);
        if(encrypt)br_ccm_get_tag(&ccm,tag);
        else ok=br_ccm_check_tag(&ccm,tag);
    }
    if(!ok)wifi_wipe(data,n);
    wifi_wipe(&ccm,sizeof(ccm));wifi_wipe(&keys,sizeof(keys));
    return ok?0:-1;
}
int wifi_ccmp_encrypt(const u8 key[16],u8* f,usize* length,usize cap,u64 pn) {
    u8 nonce[13],aad[32],tag[8];usize h,n=*length;
    if(!pn || pn>0xffffffffffffULL || n>3865 || n+16>cap || ccmp_header(f,n,nonce,aad,&h,pn))return -1;
    f[1]|=0x40;
    for(usize i=n;i>h;i--)f[i+7]=f[i-1];
    u8* c=f+h;
    c[0]=(u8)pn;c[1]=(u8)(pn>>8);c[2]=0;c[3]=0x20;for(u32 i=0;i<4;i++)c[4+i]=(u8)(pn>>(16+8*i));
    if(ccmp_run(key,nonce,aad,f+h+8,n-h,tag,1))return -1;
    cp(f+n+8,tag,8);*length=n+16;return 0;
}
int wifi_ccmp_decrypt(const u8 key[16],u8* f,usize* length,u64* replay) {
    u8 nonce[13],aad[32],tag[8];usize h,n=*length;
    if(n>3881 || ccmp_header(f,n,nonce,aad,&h,0) || n<h+16 || !(f[1]&0x40))return -1;
    u8* c=f+h;if(c[2] || (c[3]&0x3f)!=0x20)return -1;
    u64 pn=(u64)c[0]|((u64)c[1]<<8);for(u32 i=0;i<4;i++)pn|=(u64)c[4+i]<<(16+8*i);
    if(pn<=*replay || ccmp_header(f,n,nonce,aad,&h,pn))return -1;
    cp(tag,f+n-8,8);
    if(ccmp_run(key,nonce,aad,c+8,n-h-16,tag,0))return -1;
    *replay=pn;cp(c,c+8,n-h-16);*length=n-16;f[1]&=~0x40;return 0;
}
#ifndef WIFI_CRYPTO_EXTERNAL_RANDOM
/* Host tests may supply a link stub; production has no weak fallback. */
int wifi_random(u8* out,usize n) {
    u8* start=out;usize total=n;
    u32 a,b,c,d;__asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    if(!(c&(1U<<30))){wifi_wipe(start,total);return -1;}
    while(n){u8 ok=0;u32 value=0;for(u32 tries=0;tries<100 && !ok;tries++)__asm__ volatile("rdrand %0; setc %1":"=r"(value),"=qm"(ok));
        if(!ok){wifi_wipe(start,total);wifi_wipe(&value,4);return -1;}
        usize k=n<4?n:4;cp(out,&value,k);out+=k;n-=k;wifi_wipe(&value,4);}
    return 0;
}
#endif
