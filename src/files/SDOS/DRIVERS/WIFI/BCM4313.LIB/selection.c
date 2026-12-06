/* SPDX-License-Identifier: ISC */
#include "selection.h"
static int same(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int token(const char** p,char* out,usize cap) {
    while(**p==' ')(*p)++;
    usize n=0;char quote=0;
    if(**p=='"'||**p=='\'')quote=*(*p)++;
    while(**p && (quote?**p!=quote:**p!=' ')) {
        if(n+1>=cap)return -1;
        out[n++]=*(*p)++;
    }
    if(quote){if(**p!=quote)return -1;(*p)++;if(**p&&**p!=' ')return -1;}
    out[n]=0;return (int)n;
}
static int digit(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
int wifi_parse_connect(const char* p,struct WifiConnectRequest* r,char* output,usize cap) {
    for(usize i=0;i<sizeof(*r);i++)((u8*)r)[i]=0;
    output[0]=0;
    char word[256];int n=token(&p,r->ssid,sizeof(r->ssid));if(n<=0)return -1;
    int credential=0;
    while((n=token(&p,word,sizeof(word)))>0) {
        if(same(word,"--bssid")) {
            if(r->use_bssid || token(&p,word,sizeof(word))!=17)return -1;
            for(u32 i=0;i<6;i++){int a=digit(word[i*3]),b=digit(word[i*3+1]);if(a<0||b<0||(i<5&&word[i*3+2]!=':'))return -1;r->bssid[i]=(u8)(a*16+b);}
            if((r->bssid[0]&1)||!(r->bssid[0]|r->bssid[1]|r->bssid[2]|r->bssid[3]|r->bssid[4]|r->bssid[5]))return -1;
            r->use_bssid=1;
        } else if(same(word,"-o")) {if(*output || token(&p,output,cap)<=0)return -1;}
        else if(same(word,"--open")){if(credential)return -1;r->open=1;credential=1;}
        else if(same(word,"--legacy")){if(r->legacy)return -1;r->legacy=1;}
        else {
            if(credential || n<8 || n>64)return -1;
            for(int i=0;i<=n;i++)r->password[i]=word[i];
            credential=1;
        }
        for(usize i=0;i<sizeof(word);i++)((volatile char*)word)[i]=0;
    }
    return n<0 || !credential?-1:0;
}
int wifi_select_network(const struct WifiScanEntry* entries,u32 count,const struct WifiConnectRequest* r) {
    for(u32 i=0;i<count && i<WIFI_SCAN_MAX;i++) {
        const struct WifiNetwork* n=&entries[i].network;int mac=1;
        for(u32 j=0;j<6;j++)if(n->bssid[j]!=r->bssid[j])mac=0;
        if(r->use_bssid&&!mac)continue;
        if(n->ssid_length) {if(!same(n->ssid,r->ssid))continue;}
        else if(!r->use_bssid)continue;
        /* Never choose an evil-twin OPEN AP when a password was supplied. */
        if(r->open?(n->security!=0 || (entries[i].capability&16)):(n->security!=3))continue;
        return (int)i;
    }
    return -1;
}
