#include "routerspot.h"
void rs_zero(void* p,usize n){volatile u8* d=p;while(n--)*d++=0;}
void rs_copy(void* dst,const void* src,usize n){u8* d=dst;const u8* s=src;while(n--)*d++=*s++;}
void rs_move(void* dst,const void* src,usize n){u8* d=dst;const u8* s=src;if(d<s)rs_copy(d,s,n);else while(n){n--;d[n]=s[n];}}
usize rs_len(const char* s){usize n=0;while(s[n])n++;return n;}
int rs_equal(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
int rs_fold(const char* a,const char* b){while(*a&&*b){char x=*a++,y=*b++;if(x>='A'&&x<='Z')x+=32;if(y>='A'&&y<='Z')y+=32;if(x!=y)return 0;}return *a==*b;}
int rs_constant(const void* a,const void* b,usize n){const u8* x=a;const u8* y=b;u8 d=0;while(n--)d|=*x++^*y++;return d==0;}
void rs_text(struct RsText* t,const char* s){while(*s){if(t->length+1>=t->capacity){t->error=1;break;}t->data[t->length++]=*s++;}t->data[t->length]=0;}
void rs_number(struct RsText* t,u32 n){char b[11];u32 i=10;b[i]=0;do{b[--i]=(char)('0'+n%10);n/=10;}while(n);rs_text(t,b+i);}
void rs_html(struct RsText* t,const char* s,usize cap){for(usize i=0;i<cap&&s[i];i++){char b[2]={s[i],0};rs_text(t,s[i]=='&'?"&amp;":s[i]=='<'?"&lt;":s[i]=='>'?"&gt;":s[i]=='\"'?"&quot;":s[i]=='\''?"&#39;":(u8)s[i]<32?"?":b);}}
int rs_hex_random(char out[65]){u8 bytes[32];if(rs_random(bytes,sizeof(bytes)))return -1;const char* hex="0123456789abcdef";for(u32 i=0;i<32;i++){out[i*2]=hex[bytes[i]>>4];out[i*2+1]=hex[bytes[i]&15];}out[64]=0;rs_zero(bytes,sizeof(bytes));return 0;}
