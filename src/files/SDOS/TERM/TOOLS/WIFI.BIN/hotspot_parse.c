#include "hotspot_parse.h"
static int space(char c){return c==' '||c=='\t';}
static int same(const char* a,const char* b) {
    while(*a&&*b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}
    return *a==*b;
}
/* 0=end, 1=token (including quoted empty), -1=malformed/too long. */
static int token(const char** args,char* out,usize capacity,int* quoted) {
    const char* p=*args;usize n=0;char quote=0;
    while(space(*p))p++;
    *quoted=0;out[0]=0;if(!*p){*args=p;return 0;}
    if(*p=='"'||*p=='\''){quote=*p++;*quoted=1;}
    while(*p&&(quote?*p!=quote:!space(*p))) {
        if((u8)*p<32||(u8)*p==127)return -1;
        if(!quote&&(*p=='"'||*p=='\''))return -1;
        if(quote&&*p=='\\'&&(p[1]==quote||p[1]=='\\'))p++;
        if(n+1>=capacity)return -1;
        out[n++]=*p++;
    }
    if(quote){if(*p!=quote)return -1;p++;if(*p&&!space(*p))return -1;}
    out[n]=0;*args=p;return 1;
}
const char* wifi_parse_hotspot(const char* args,struct WifiHotspotCommand* result) {
    char word[256]={0};int quoted=0,rc;const char* error="Malformed quotes or argument too long.";
    if(!result)return "Missing command output buffer.";
    wifi_secret_clear(result,sizeof(*result));
    if(!args)return "Missing HOTSPOT command.";
    result->config.size=sizeof(result->config);
    result->timeout_seconds=WIFI_HOTSPOT_DEFAULT_OTP_SECONDS;
    rc=token(&args,word,sizeof(word),&quoted);if(rc<0)goto fail;
    if(!rc){error="Missing HOTSPOT command.";goto fail;}
    if(same(word,"ENABLE"))result->operation=WIFI_HOTSPOT_ENABLE;
    else if(same(word,"DISABLE"))result->operation=WIFI_HOTSPOT_DISABLE;
    else if(same(word,"STATUS"))result->operation=WIFI_HOTSPOT_STATUS;
    else if(same(word,"SETPASSWD"))result->operation=WIFI_HOTSPOT_SETPASSWD;
    else if(same(word,"OTP"))result->operation=WIFI_HOTSPOT_OTP;
    else if(same(word,"MODE"))result->operation=WIFI_HOTSPOT_MODE;
    else {error="Unknown HOTSPOT command.";goto fail;}
    if(result->operation==WIFI_HOTSPOT_ENABLE) {
        rc=token(&args,result->config.ssid,sizeof(result->config.ssid),&quoted);
        if(rc!=1||!wifi_valid_ssid(result->config.ssid)){error="SSID must contain 1..32 bytes with valid quoting.";goto fail;}
    }
    rc=token(&args,word,sizeof(word),&quoted);if(rc<0)goto fail;
    if(result->operation==WIFI_HOTSPOT_ENABLE||result->operation==WIFI_HOTSPOT_SETPASSWD) {
        if(rc==1&&(quoted||!same(word,"-O"))) {
            if(!wifi_valid_password(word)){error="WPA2 password must be 8..63 printable ASCII characters or exactly 64 hex digits.";goto fail;}
            usize n=wifi_bounded_length(word,sizeof(word));
            for(usize i=0;i<=n;i++)result->config.password[i]=word[i];
            result->config.mode=WIFI_HOTSPOT_PASSWORD;
            wifi_secret_clear(word,sizeof(word));
            rc=token(&args,word,sizeof(word),&quoted);if(rc<0)goto fail;
        } else if(result->operation==WIFI_HOTSPOT_SETPASSWD) {
            error="SETPASSWD requires a WPA2 password.";goto fail;
        }
    } else if(result->operation==WIFI_HOTSPOT_MODE) {
        if(rc!=1){error="MODE requires OTP, PASSWORD, or OPEN.";goto fail;}
        if(same(word,"OTP"))result->config.mode=WIFI_HOTSPOT_OTP_ONLY;
        else if(same(word,"PASSWORD"))result->config.mode=WIFI_HOTSPOT_PASSWORD;
        else if(same(word,"OPEN"))result->config.mode=WIFI_HOTSPOT_OPEN;
        else {error="MODE requires OTP, PASSWORD, or OPEN.";goto fail;}
        rc=token(&args,word,sizeof(word),&quoted);if(rc<0)goto fail;
    } else if(result->operation==WIFI_HOTSPOT_OTP&&rc==1&&(quoted||!same(word,"-O"))) {
        u32 seconds=0;
        for(usize i=0;word[i];i++) {
            if(word[i]<'0'||word[i]>'9'||seconds>WIFI_HOTSPOT_MAX_OTP_SECONDS/10U){error="OTP lifetime must be an integer from 1 to 86400 seconds.";goto fail;}
            seconds=seconds*10U+(u32)(word[i]-'0');
        }
        if(!seconds||seconds>WIFI_HOTSPOT_MAX_OTP_SECONDS){error="OTP lifetime must be an integer from 1 to 86400 seconds.";goto fail;}
        result->timeout_seconds=seconds;
        rc=token(&args,word,sizeof(word),&quoted);if(rc<0)goto fail;
    }
    if(rc==1) {
        if(quoted||!same(word,"-O")){error="Unexpected argument; only trailing -o /report.txt is supported.";goto fail;}
        rc=token(&args,result->output,sizeof(result->output),&quoted);
        if(rc!=1||result->output[0]!='/'){error="-o requires one absolute report path (quote paths containing spaces).";goto fail;}
        rc=token(&args,word,sizeof(word),&quoted);
        if(rc){error="Unexpected argument after report path.";goto fail;}
    }
    wifi_secret_clear(word,sizeof(word));return 0;
fail:
    wifi_secret_clear(word,sizeof(word));wifi_secret_clear(result,sizeof(*result));return error;
}
