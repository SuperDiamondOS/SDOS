/* SFTP version 3 (draft-ietf-secsh-filexfer-02), as used by sftp, scp, WinSCP
   and FileZilla. Requests run as the user who signed in; the kernel checks
   every path. Files are written front to back: writing in the middle of an
   existing file is refused, continuing an upload at its end works. */
#define SFTP_PACKET 70000U
#define SFTP_OUT 131072U
#define SFTP_HANDLES 32
#define SFTP_CHUNK 32768U
#define SFTP_AHEAD (256U*1024U)
enum {FX_OK,FX_EOF,FX_NO_FILE,FX_DENIED,FX_FAILURE,FX_BAD,FX_UNSUPPORTED=8};
struct SftpHandle {
    int used,dir,write,append;
    u32 serial,index;
    char path[SRV_PATH];
    struct Upload up;
    u8* ahead;u32 ahead_at;usize ahead_n;
};
struct Sftp {
    struct UserInfo* user;
    int bad;
    u32 serial;
    const u8* p;usize n,at;              /* request being read */
    usize out_n;                         /* answers not sent yet */
    struct SftpHandle handles[SFTP_HANDLES];
    u8 out[SFTP_OUT];
};
static u32 fx_u32(struct Sftp* s){if(s->n-s->at<4){s->bad=1;s->at=s->n;return 0;}s->at+=4;return be32(s->p+s->at-4);}
static const u8* fx_blob(struct Sftp* s,u32* n){
    *n=fx_u32(s);if(s->bad||*n>s->n-s->at){s->bad=1;*n=0;return s->p;}
    s->at+=*n;return s->p+s->at-*n;
}
/* Paths are relative to the user's home. */
static int fx_path(struct Sftp* s,char* out){
    char name[SRV_PATH];u32 n;const u8* b=fx_blob(s,&n);out[0]=0;
    if(s->bad||n>=sizeof(name))return -1;
    for(u32 i=0;i<n;i++)if(!b[i])return -1;
    s_move(name,b,n);name[n]=0;return path_join(out,SRV_PATH,s->user->home,name);
}
/* Answers: the length in front is filled in by fx_end. Room was checked. */
static usize fx_begin(struct Sftp* s,u8 type,u32 id){usize at=s->out_n;s->out[at+4]=type;put_be32(s->out+at+5,id);s->out_n=at+9;return at;}
static void fx_end(struct Sftp* s,usize at){put_be32(s->out+at,(u32)(s->out_n-at-4));}
static void fx_put32(struct Sftp* s,u32 v){put_be32(s->out+s->out_n,v);s->out_n+=4;}
static void fx_text(struct Sftp* s,const char* t){usize n=s_len(t);fx_put32(s,(u32)n);s_move(s->out+s->out_n,t,n);s->out_n+=n;}
static void fx_status(struct Sftp* s,u32 id,u32 code,const char* why){
    static const char* const text[]={"OK","End of file","No such file or folder","Permission denied","Failed","Bad request","","","Not supported"};
    usize at=fx_begin(s,101,id);fx_put32(s,code);fx_text(s,why?why:text[code]);fx_text(s,"");fx_end(s,at);
}
static void fx_attrs(struct Sftp* s,const struct FsMetadata* m,int link){
    u32 when=time_unix(&m->modified);
    fx_put32(s,1|4|8);fx_put32(s,0);fx_put32(s,m->is_directory||link?0:m->byte_size);
    fx_put32(s,link?0120777:m->is_directory?040755:m->attributes&1?0100444:0100644);fx_put32(s,when);fx_put32(s,when);
}
static struct SftpHandle* fx_handle(struct Sftp* s){
    u32 n;const u8* b=fx_blob(s,&n);if(s->bad||n!=8)return 0;
    u32 i=be32(b);if(i>=SFTP_HANDLES||!s->handles[i].used||s->handles[i].serial!=be32(b+4))return 0;
    return &s->handles[i];
}
static struct SftpHandle* fx_new(struct Sftp* s,const char* path){
    for(int i=0;i<SFTP_HANDLES;i++)if(!s->handles[i].used){
        struct SftpHandle* h=&s->handles[i];s_zero(h,sizeof(*h));
        h->used=1;h->serial=++s->serial;s_set(h->path,sizeof(h->path),path);return h;
    }
    return 0;
}
static int fx_release(struct SftpHandle* h){
    int rc=h->write?upload_close(&h->up):0;
    if(h->ahead)api->mem_free(h->ahead);
    h->ahead=0;h->used=0;return rc;
}
static void fx_answer_handle(struct Sftp* s,u32 id,struct SftpHandle* h){
    usize at=fx_begin(s,102,id);fx_put32(s,8);fx_put32(s,(u32)(h-s->handles));fx_put32(s,h->serial);fx_end(s,at);
}
static void fx_open(struct Sftp* s,u32 id){
    char path[SRV_PATH];struct FsMetadata m;
    int bad=fx_path(s,path);u32 flags=fx_u32(s);
    if(bad||s->bad){fx_status(s,id,FX_BAD,0);return;}
    int exists=!file_stat(path,&m);
    if(exists&&m.is_directory){fx_status(s,id,FX_FAILURE,"Is a folder");return;}
    if(!exists&&!(flags&8)){fx_status(s,id,FX_NO_FILE,0);return;}
    if(exists&&(flags&32)&&(flags&8)){fx_status(s,id,FX_FAILURE,"Already exists");return;}
    struct SftpHandle* h=fx_new(s,path);if(!h){fx_status(s,id,FX_FAILURE,"Too many open files");return;}
    if(flags&2){
        h->write=1;h->append=(flags&4)!=0;
        if(upload_open(&h->up,path,(flags&16)!=0)){(void)fx_release(h);fx_status(s,id,FX_DENIED,"Cannot write there");return;}
    }else{
        /* Find out about missing read permission now, not at the first read. */
        u8 b;usize got=0;
        if(m.byte_size&&api->fs_read_area(path,0,&b,1,&got)){(void)fx_release(h);fx_status(s,id,FX_DENIED,0);return;}
    }
    fx_answer_handle(s,id,h);
}
static void fx_read(struct Sftp* s,u32 id){
    struct SftpHandle* h=fx_handle(s);u32 high=fx_u32(s),offset=fx_u32(s),want=fx_u32(s);
    if(!h||h->dir||s->bad){fx_status(s,id,FX_BAD,0);return;}
    if(high){fx_status(s,id,FX_EOF,0);return;}
    if(h->write&&upload_flush(&h->up)){fx_status(s,id,FX_FAILURE,0);return;}
    if(want>SFTP_CHUNK)want=SFTP_CHUNK;
    if(!h->ahead&&!(h->ahead=api->mem_alloc(SFTP_AHEAD))){fx_status(s,id,FX_FAILURE,"Out of memory");return;}
    if(h->write||offset<h->ahead_at||offset-h->ahead_at>=h->ahead_n){
        usize size=0,got=0;h->ahead_n=0;h->ahead_at=offset;
        if(api->fs_get_file_size(h->path,&size)){fx_status(s,id,FX_FAILURE,0);return;}
        if(offset>=size){fx_status(s,id,FX_EOF,0);return;}
        size-=offset;if(size>SFTP_AHEAD)size=SFTP_AHEAD;
        if(api->fs_read_area(h->path,offset,h->ahead,size,&got)||!got){fx_status(s,id,FX_FAILURE,"Read error");return;}
        h->ahead_n=got;
    }
    usize skip=offset-h->ahead_at,n=h->ahead_n-skip;if(n>want)n=want;
    usize at=fx_begin(s,103,id);fx_put32(s,(u32)n);s_move(s->out+s->out_n,h->ahead+skip,n);s->out_n+=n;fx_end(s,at);
}
static void fx_write(struct Sftp* s,u32 id){
    struct SftpHandle* h=fx_handle(s);u32 high=fx_u32(s),offset=fx_u32(s),n;const u8* p=fx_blob(s,&n);
    if(!h||!h->write||s->bad){fx_status(s,id,FX_BAD,0);return;}
    if(high){fx_status(s,id,FX_FAILURE,"Files are limited to 4 GiB");return;}
    if(h->append)offset=h->up.size+(u32)h->up.used;
    int rc=upload_write(&h->up,offset,p,n);
    if(rc==-2)fx_status(s,id,FX_UNSUPPORTED,"SDOS can only write files from front to back");
    else fx_status(s,id,rc?FX_FAILURE:FX_OK,rc?"Write error (disk full?)":0);
}
static void fx_stat(struct Sftp* s,u32 id,const char* path,int follow){
    struct FsMetadata m;char target[SRV_PATH];
    int link=!follow&&file_is_link(path,target,sizeof(target)),missing=file_stat(path,&m);
    if(missing&&!link){fx_status(s,id,FX_NO_FILE,0);return;}
    usize at=fx_begin(s,105,id);fx_attrs(s,&m,link);fx_end(s,at);
}
static void fx_setstat(struct Sftp* s,u32 id,const char* path,struct SftpHandle* h){
    u32 flags=fx_u32(s);struct FsMetadata m;
    if(h&&h->write&&upload_flush(&h->up)){fx_status(s,id,FX_FAILURE,0);return;}
    if(file_stat(path,&m)){fx_status(s,id,FX_NO_FILE,0);return;}
    if(flags&1){
        u32 high=fx_u32(s),size=fx_u32(s);
        if(high||(size&&size!=m.byte_size)){fx_status(s,id,FX_UNSUPPORTED,0);return;}
        if(!size&&m.byte_size){
            if(api->fs_write_file(path,"",0)){fx_status(s,id,FX_FAILURE,0);return;}
            if(h&&h->write)h->up.size=0;
        }
    }
    if(flags&2){(void)fx_u32(s);(void)fx_u32(s);}   /* owner and mode have no SDOS equivalent */
    if(flags&4)(void)fx_u32(s);
    if(flags&8){
        (void)fx_u32(s);u32 when=fx_u32(s);
        if(!s->bad&&file_set_time(path,when)){fx_status(s,id,FX_FAILURE,"Cannot set the time");return;}
    }
    fx_status(s,id,s->bad?FX_BAD:FX_OK,0);
}
static void fx_readdir(struct Sftp* s,u32 id){
    struct SftpHandle* h=fx_handle(s);
    if(!h||!h->dir){fx_status(s,id,FX_BAD,0);return;}
    usize at=fx_begin(s,104,id),count_at=s->out_n;u32 count=0;fx_put32(s,0);
    int rc=0;
    while(count<64&&s->out_n-at<30000U){
        struct FsDirEntry e;struct FsMetadata m;char path[SRV_PATH],target[SRV_PATH],line[FS_NAME_MAX+96];
        rc=file_list(h->path,h->index,&e);if(rc)break;
        h->index++;
        int dots=s_eq(e.name,".")||s_eq(e.name,"..");
        s_zero(&m,sizeof(m));
        int link=0;
        if(!dots&&!path_join(path,sizeof(path),h->path,e.name)){
            link=file_is_link(path,target,sizeof(target));(void)file_stat(path,&m);
        }
        m.is_directory=e.is_directory;if(!m.byte_size)m.byte_size=e.size;
        file_long_name(line,sizeof(line),e.name,&m,link,s->user->name);
        fx_text(s,e.name);fx_text(s,line);fx_attrs(s,&m,link);count++;
    }
    if(!count){s->out_n=at;fx_status(s,id,rc<0?FX_FAILURE:FX_EOF,0);return;}
    put_be32(s->out+count_at,count);fx_end(s,at);
}
/* replace: the old target survives until the new one is in place. */
static int fx_rename(const char* from,const char* to,int replace){
    struct FsMetadata m;char keep[SRV_PATH];
    if(s_eq(from,to))return 0;
    if(file_stat(to,&m))return api->fs_rename(from,to);
    if(!replace||m.is_directory)return -1;
    if(!s_set(keep,sizeof(keep),to)||!s_add(keep,sizeof(keep),".sftp-old")||api->fs_rename(to,keep))return -1;
    if(api->fs_rename(from,to)){(void)api->fs_rename(keep,to);return -1;}
    return api->fs_delete_file(keep);
}
static void fx_name(struct Sftp* s,u32 id,const char* name){
    usize at=fx_begin(s,104,id);fx_put32(s,1);fx_text(s,name);fx_text(s,name);fx_put32(s,0);fx_end(s,at);
}
/* One request; s->out has room for the largest answer. */
static void sftp_request(struct Sftp* s,const u8* p,usize n){
    char path[SRV_PATH],other[SRV_PATH];struct FsMetadata m;
    s->p=p+1;s->n=n-1;s->at=0;s->bad=0;
    u8 op=p[0];
    if(op==1){
        usize at=s->out_n;s->out[at+4]=2;put_be32(s->out+at+5,3);s->out_n=at+9;
        fx_text(s,"posix-rename@openssh.com");fx_text(s,"1");fx_end(s,at);return;
    }
    u32 id=fx_u32(s);
    switch(op){
    case 3:fx_open(s,id);return;
    case 4:{struct SftpHandle* h=fx_handle(s);if(!h)fx_status(s,id,FX_BAD,0);else fx_status(s,id,fx_release(h)?FX_FAILURE:FX_OK,0);return;}
    case 5:fx_read(s,id);return;
    case 6:fx_write(s,id);return;
    case 8:case 10:{
        struct SftpHandle* h=fx_handle(s);if(!h){fx_status(s,id,FX_BAD,0);return;}
        if(op==10){fx_setstat(s,id,h->path,h);return;}
        if(h->write)(void)upload_flush(&h->up);
        fx_stat(s,id,h->path,1);return;}
    case 12:fx_readdir(s,id);return;
    }
    if(op==200){
        u32 len;const u8* name=fx_blob(s,&len);
        if(len!=24||!listed("posix-rename@openssh.com",24,(const char*)name,24)){fx_status(s,id,FX_UNSUPPORTED,0);return;}
    }
    if(fx_path(s,path)){fx_status(s,id,FX_NO_FILE,"Bad path");return;}
    switch(op){
    case 7:case 17:fx_stat(s,id,path,op==17);return;
    case 9:fx_setstat(s,id,path,0);return;
    case 11:{
        if(file_stat(path,&m)||!m.is_directory){fx_status(s,id,FX_NO_FILE,0);return;}
        struct FsDirEntry e;if(file_list(path,0,&e)<0){fx_status(s,id,FX_DENIED,0);return;}
        struct SftpHandle* h=fx_new(s,path);if(!h){fx_status(s,id,FX_FAILURE,"Too many open files");return;}
        h->dir=1;fx_answer_handle(s,id,h);return;}
    case 13:
        if(file_stat(path,&m)&&!file_is_link(path,other,sizeof(other))){fx_status(s,id,FX_NO_FILE,0);return;}
        fx_status(s,id,api->fs_delete_file(path)?FX_FAILURE:FX_OK,0);return;
    case 14:fx_status(s,id,!file_stat(path,&m)?FX_FAILURE:api->fs_mkdir(path)?FX_DENIED:FX_OK,0);return;
    case 15:fx_status(s,id,file_stat(path,&m)?FX_NO_FILE:api->fs_rmdir(path)?FX_FAILURE:FX_OK,0);return;
    case 16:fx_name(s,id,path);return;
    case 18:case 200:
        if(fx_path(s,other)){fx_status(s,id,FX_NO_FILE,"Bad path");return;}
        fx_status(s,id,file_stat(path,&m)?FX_NO_FILE:fx_rename(path,other,op==200)?FX_FAILURE:FX_OK,0);return;
    case 19:if(file_is_link(path,other,sizeof(other)))fx_name(s,id,other);else fx_status(s,id,FX_FAILURE,"Not a link");return;
    case 20:{
        /* OpenSSH sends the target first. */
        char link[SRV_PATH];if(fx_path(s,link)){fx_status(s,id,FX_NO_FILE,"Bad path");return;}
        fx_status(s,id,!api->fs_symlink?FX_UNSUPPORTED:api->fs_symlink(path,link)?FX_FAILURE:FX_OK,0);return;}
    }
    fx_status(s,id,FX_UNSUPPORTED,0);
}
static void sftp_end(struct Sftp* s){for(int i=0;i<SFTP_HANDLES;i++)if(s->handles[i].used)(void)fx_release(&s->handles[i]);}
