#include "json.h"
int rs_string(char* out,u32 cap,const char* s){usize n=rs_len(s);if(n>=cap)return -1;rs_copy(out,s,n+1);return 0;}
void rs_hex(struct RsText* t,const u8* p,u32 n){const char* h="0123456789abcdef";while(n--){char s[3]={h[*p>>4],h[*p&15],0};rs_text(t,s);p++;}}
static int digit(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
int rs_unhex(const char* s,u8* out,u32 n){if(rs_len(s)!=n*2)return -1;for(u32 i=0;i<n;i++){int a=digit(s[2*i]),b=digit(s[2*i+1]);if(a<0||b<0)return -1;out[i]=(u8)(16*a+b);}return 0;}
void rs_json_string(struct RsText* t,const char* s){rs_text(t,"\"");while(*s){char b[3]={0,0,0};if(*s=='\"'||*s=='\\'){b[0]='\\';b[1]=*s;}else if((u8)*s<32){t->error=1;return;}else b[0]=*s;rs_text(t,b);s++;}rs_text(t,"\"");}
int rs_decimal(const char* s,u32* out){u32 n=0;if(!*s)return -1;while(*s){if(*s<'0'||*s>'9'||n>(0xffffffffU-(u32)(*s-'0'))/10)return -1;n=n*10+(u32)(*s++-'0');}*out=n;return 0;}
int rs_ip_parse(const char* s,u8 out[4]){for(u32 i=0;i<4;i++){u32 n=0,count=0;while(*s>='0'&&*s<='9'){n=n*10+(u32)(*s++-'0');if(++count>3||n>255)return -1;}if(!count||(*s!=(i==3?0:'.')))return -1;out[i]=(u8)n;if(i!=3)s++;}return 0;}
void rs_ip_text(struct RsText* t,const u8 p[4]){for(u32 i=0;i<4;i++){if(i)rs_text(t,".");rs_number(t,p[i]);}}
static void white(struct RsJson* j){while(*j->p==' '||*j->p=='\n'||*j->p=='\r'||*j->p=='\t')j->p++;}
int rs_json_read_string(struct RsJson* j,char* out,u32 cap){u32 n=0;white(j);if(*j->p++!='\"')return j->error=-1;while(*j->p&&*j->p!='\"'){u8 c=(u8)*j->p++;if(c=='\\'){c=(u8)*j->p++;if(c!='\\'&&c!='\"'&&c!='/')return j->error=-1;}if(c<32||c>126||n+1>=cap)return j->error=-1;out[n++]=(char)c;}if(*j->p!='\"')return j->error=-1;j->p++;out[n]=0;return 0;}
int rs_json_read_number(struct RsJson* j,u32* out){char b[11];u32 n=0;white(j);while(*j->p>='0'&&*j->p<='9'){if(n>=10)return j->error=-1;b[n++]=*j->p++;}b[n]=0;if((n>1&&b[0]=='0')||rs_decimal(b,out))return j->error=-1;return 0;}
int rs_json_begin(struct RsJson* j,const char* s){j->p=s;j->error=0;j->first=1;white(j);if(*j->p!='{')return j->error=-1;j->p++;return 0;}
int rs_json_next(struct RsJson* j,char* key,u32 cap){if(j->error)return -1;white(j);if(*j->p=='}'){j->p++;white(j);return *j->p?(j->error=-1):0;}if(!j->first){if(*j->p!=',')return j->error=-1;j->p++;}j->first=0;if(rs_json_read_string(j,key,cap))return -1;white(j);if(*j->p!=':')return j->error=-1;j->p++;return 1;}
