#ifndef SDOS_RIGHTS_H
#define SDOS_RIGHTS_H
/* The names below /dev, which is no folder on a drive (fs_dispatch.c). */
#include "users_api.h"
struct RightName {unsigned int bit;const char* name;};
static const struct RightName right_table[]={
#define RIGHT_ROW(bit,file,permission,text) {bit,file},
    USER_RIGHT_LIST(RIGHT_ROW)
#undef RIGHT_ROW
};
#define RIGHT_COUNT (sizeof(right_table)/sizeof(right_table[0]))
/* What follows folder in path: "" for the folder itself, 0 if it is not in there. Any case. */
static inline const char* right_below(const char* path,const char* folder){
    for(;*folder;path++,folder++){char c=*path>='A'&&*path<='Z'?(char)(*path+32):*path;if(c!=*folder)return 0;}
    return !*path?path:*path=='/'?path+1:0;
}
static inline int right_device(const char* path){return path&&right_below(path,"/dev")!=0;}
/* The bit of /dev/allow/NAME, 0 for anything else. */
static inline unsigned int right_bit(const char* path){
    const char* name=path?right_below(path,"/dev/allow"):0;if(!name||!*name)return 0;
    for(unsigned int i=0;i<RIGHT_COUNT;i++){const char* rest=right_below(name,right_table[i].name);if(rest&&!*rest&&rest[-1]!='/')return right_table[i].bit;}
    return 0;
}
#endif
