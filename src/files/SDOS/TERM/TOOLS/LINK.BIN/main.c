#include "user_api.h"

#define LINK_PATH_CAP 1024

static int link_equal(const char* a,const char* b) {
    while(*a&&*b) {
        char c=*a++;
        if(c>='a'&&c<='z')c-=32;
        if(c!=*b++)return 0;
    }
    return !*a&&!*b;
}

/* Quotes enclose a whole argument; no expansion or escape processing. */
static int link_parse(const char* p,char args[3][LINK_PATH_CAP]) {
    int count=0;
    if(!p)return 0;
    while(*p) {
        while(*p==' '||*p=='\t')p++;
        if(!*p)break;
        if(count==3)return -1;
        char quote=0;
        if(*p=='"'||*p=='\'')quote=*p++;
        usize n=0;
        while(*p&&(quote?*p!=quote:*p!=' '&&*p!='\t')) {
            if((!quote&&(*p=='"'||*p=='\''))||(u8)*p<32||n+1>=LINK_PATH_CAP)return -1;
            args[count][n++]=*p++;
        }
        if(quote) {
            if(*p!=quote)return -1;
            p++;
            if(*p&&*p!=' '&&*p!='\t')return -1;
        }
        if(!n)return -1;
        args[count++][n]=0;
    }
    return count;
}

static void link_help(const struct KernelApi* api) {
    api->print("LINK CREATE <target> <link>\n"
               "LINK READ <path>\n"
               "LINK REMOVE <path>\n"
               "Quote paths containing spaces with single or double quotes.\n"
               "REMOVE deletes the link itself, not its target.\n");
}

void app_main(const struct KernelApi* api) {
    char args[3][LINK_PATH_CAP],target[LINK_PATH_CAP]={0};
    int count=link_parse(api->get_command_line?api->get_command_line():0,args);
    if(count==3&&link_equal(args[0],"CREATE")) {
        if(!api->fs_symlink) {api->print("LINK CREATE API unavailable.\n");return;}
        api->print(api->fs_symlink(args[1],args[2])?
                   "LINK CREATE failed (permission denied, invalid path, or link already exists).\n":
                   "Link created.\n");
        return;
    }
    if(count==2&&(link_equal(args[0],"READ")||link_equal(args[0],"REMOVE"))) {
        int remove=link_equal(args[0],"REMOVE");
        if(!api->fs_readlink||(remove&&!api->fs_delete_file)) {
            api->print("LINK API unavailable.\n");return;
        }
        /* Do not let REMOVE turn into an ordinary file deletion. */
        if(api->fs_readlink(args[1],target,sizeof(target))) {
            api->print(remove?"LINK REMOVE refused (not a readable link).\n":
                              "LINK READ failed (not a link, permission denied, or target too long).\n");return;
        }
        target[sizeof(target)-1]=0;
        if(remove)api->print(api->fs_delete_file(args[1])?
                             "LINK REMOVE failed (permission denied or I/O error).\n":"Link removed.\n");
        else {api->print(target);api->print("\n");}
        return;
    }
    link_help(api);
}
