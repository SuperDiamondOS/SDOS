#ifndef SDOS_CLIPBOARD_STORE_H
#define SDOS_CLIPBOARD_STORE_H
#include "clipboard_api.h"
#include "../users/users.h"
#include "../volume/volume.h"
#include "../fat32/fat32.h"
#include "../disk/fs_dispatch.h"

/* Included only by desktop.c: one store for every process and architecture.
   These bounded operations do not yield; desktop_control's API gate defers
   preemption while copying. No pointer into a caller is retained. */
#define CLIPBOARD_USERS 32
struct ClipboardSlot {int used;u32 uid;struct ClipboardData value;};
static struct ClipboardSlot clipboard_slots[CLIPBOARD_USERS];

static int clipboard_path(const char* path,char* canonical,u32* flags) {
    char resolved[CLIPBOARD_PATH_CAPACITY],link[CLIPBOARD_PATH_CAPACITY];
    if(users_normalize_path(path,link,sizeof(link)))return CLIPBOARD_INVALID;
    if(users_fs_prepare_mode(link,resolved,sizeof(resolved),0,0))return CLIPBOARD_DENIED;
    if(fs_dispatch_path(resolved)) {
        usize n=0;while(resolved[n]){canonical[n]=resolved[n];n++;}canonical[n]=0;
    }else if(fat32_canonical_path(resolved,canonical,CLIPBOARD_PATH_CAPACITY))return CLIPBOARD_INVALID;
    *flags=volume_readlink(canonical,link,sizeof(link))==0?1U:0;
    return CLIPBOARD_OK;
}

static int clipboard_control(u32 op,void* data,usize size) {
    u32 uid,groups;
    if(op!=DESK_CLIPBOARD_SET&&op!=DESK_CLIPBOARD_GET&&op!=DESK_CLIPBOARD_CLEAR)
        return CLIPBOARD_INVALID;
    if(op==DESK_CLIPBOARD_CLEAR ? (data!=0||size!=0) :
       (!data||size!=sizeof(struct ClipboardData)))return CLIPBOARD_INVALID;
    if(!users_identity(&uid,&groups))return CLIPBOARD_DENIED;
    /* An app shares the clipboard of its person with that permission, else it has one of its own. */
    if(!users_refused(USER_RIGHT_CLIPBOARD))uid=users_owner(uid);
    else if(users_owner(uid)==uid)return CLIPBOARD_DENIED;
    struct ClipboardSlot* slot=0;
    struct ClipboardSlot* empty=0;
    for(int i=0;i<CLIPBOARD_USERS;i++) {
        struct ClipboardSlot* s=&clipboard_slots[i];
        if(s->used&&!users_uid_exists(s->uid))*s=(struct ClipboardSlot){0};
        if(s->used&&s->uid==uid)slot=s;
        if(!s->used&&!empty)empty=s;
    }
    if(op==DESK_CLIPBOARD_CLEAR) {
        if(slot)*slot=(struct ClipboardSlot){0};
        return CLIPBOARD_OK;
    }
    if(op==DESK_CLIPBOARD_GET) {
        *(struct ClipboardData*)data=slot?slot->value:(struct ClipboardData){0};
        return CLIPBOARD_OK;
    }
    const struct ClipboardData* in=data;
    if((in->format!=CLIPBOARD_TEXT&&in->format!=CLIPBOARD_FILE&&in->format!=CLIPBOARD_FILES)||
       in->length>=CLIPBOARD_CAPACITY||in->data[in->length])return CLIPBOARD_INVALID;
    if(in->format!=CLIPBOARD_FILES)
        for(u32 i=0;i<in->length;i++)if(!in->data[i])return CLIPBOARD_INVALID;
    struct ClipboardData value={.format=in->format,.length=in->length};
    if(in->format==CLIPBOARD_FILE||in->format==CLIPBOARD_FILES) {
        u32 pos=0;value.length=0;
        if(!in->length)return CLIPBOARD_INVALID;
        do {
            u32 end=pos;while(end<in->length&&in->data[end])end++;
            if(end==pos||end-pos>=CLIPBOARD_PATH_CAPACITY||in->data[pos]!='/')return CLIPBOARD_INVALID;
            if(in->format==CLIPBOARD_FILES&&end==in->length)return CLIPBOARD_INVALID;
            char canonical[CLIPBOARD_PATH_CAPACITY];u32 flags=0;
            int rc=clipboard_path(in->data+pos,canonical,&flags);
            if(rc)return rc;
            if(flags)return CLIPBOARD_INVALID;
            u32 n=0;while(canonical[n])n++;
            if(n<=1)return CLIPBOARD_INVALID;
            if(value.length+n+1>=CLIPBOARD_CAPACITY)return CLIPBOARD_FULL;
            for(u32 i=0;i<n;i++)value.data[value.length++]=canonical[i];
            if(in->format==CLIPBOARD_FILES)value.length++;
            pos=end+1;
        } while(in->format==CLIPBOARD_FILES&&pos<in->length);
    } else {
        for(u32 i=0;i<in->length;i++)value.data[i]=in->data[i];
    }
    if(!slot)slot=empty;
    if(!slot)return CLIPBOARD_FULL;
    *slot=(struct ClipboardSlot){.used=1,.uid=uid,.value=value};
    return CLIPBOARD_OK;
}
#endif
