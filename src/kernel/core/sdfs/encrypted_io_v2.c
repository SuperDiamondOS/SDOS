#include "encrypted_io_v2.h"
#include <string.h>

#define HSIZE 4096U
#define HTAG 4080U
#define WSALT 320U
#define WNONCE 352U
#define WDATA 364U
#define WTAG 396U
#define PHASE 412U
#define EPOCH 416U
#define OLD_EPOCH 424U
#define CURSOR 432U
#define OLD_SALT 448U
#define OLD_NONCE 480U
#define OLD_DATA 492U
#define OLD_TAG 524U
#define H_SALT 540U
#define H_RESERVED 572U
#define RSIZE 4608U
#define RTAG 72U
#define RGEN 88U
#define REPOCH 96U
#define JSTATE 16U
#define JPAYLOAD 18U
#define JTAG 496U
#define MAX64 (~(sdfs_u64)0)

/* One home record per block. Two tiny authenticated journal descriptors protect
   the reusable redo area; they are not permanent copies of filesystem blocks. */
struct SdfsEncryptedV2 {
    struct SdfsIo physical, logical;
    struct SdfsEncryptedHooks hooks;
    struct SdfsEncryptedInfo info;
    unsigned char dak[32], old_dak[32];
    unsigned char header[HSIZE], scratch[HSIZE];
    unsigned char record[RSIZE], redo[RSIZE], plain[4096];
    unsigned char journal[2][512];
    sdfs_u64 epoch, old_epoch, cursor, journal_generation, pending_block;
    unsigned phase, active_slot, journal_slot, pending, busy, poisoned, flush_enabled;
    int error;
};
static const unsigned char nonce0[12] = {0};
static const unsigned char rmagic[8] = {'S','D','F','S','R','2','\r','\n'};
static const unsigned char jmagic[8] = {'S','D','F','S','J','2','\r','\n'};
static sdfs_u32 u32(const unsigned char* p) {
    return (sdfs_u32)p[0]|(sdfs_u32)p[1]<<8|(sdfs_u32)p[2]<<16|(sdfs_u32)p[3]<<24;
}
static sdfs_u64 u64(const unsigned char* p) { return (sdfs_u64)u32(p)|(sdfs_u64)u32(p+4)<<32; }
static void w32(unsigned char* p,sdfs_u32 n) { for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i)); }
static void w64(unsigned char* p,sdfs_u64 n) { w32(p,(sdfs_u32)n);w32(p+4,(sdfs_u32)(n>>32)); }
static int zero(const unsigned char* p,sdfs_size n) { unsigned b=0;while(n--)b|=*p++;return !b; }
static sdfs_u32 header_crc(const unsigned char* h) {
    sdfs_u32 c=~0U;
    for(unsigned i=0;i<HSIZE;i++){
        c^=i>=H_RESERVED&&i<H_RESERVED+4?0:h[i];
        for(unsigned bit=0;bit<8;bit++)c=(c>>1)^(0xedb88320U&(0U-(c&1U)));
    }
    return ~c;
}
static sdfs_u64 div9(sdfs_u64 n) {
    sdfs_u64 q=0;unsigned rem=0;
    for(unsigned bit=64;bit--;){rem=(rem<<1)|(unsigned)((n>>bit)&1);if(rem>=9){rem-=9;q|=(sdfs_u64)1<<bit;}}
    return q;
}
static sdfs_u64 sectors(const struct SdfsIo* io) {
    return io&&io->sector_count>=32?div9(io->sector_count-32)*8:0;
}
static int valid_io(const struct SdfsIo* io) { return io&&io->read&&io->alloc&&io->free&&sectors(io); }
static int valid_password(const void* p,sdfs_size n) { return p&&n&&n<=SDFS_CRYPTO_PASSWORD_MAX; }
static int valid_rounds(sdfs_u32 n) { return n>=SDFS_CRYPTO_KDF_MIN_ROUNDS&&n<=SDFS_CRYPTO_KDF_MAX_ROUNDS; }
static int cr(int n) {
    if(n==SDFS_CRYPTO_AUTH)return SDFS_AUTH;
    if(n==SDFS_CRYPTO_ENTROPY)return SDFS_ENTROPY;
    if(n==SDFS_CRYPTO_CANCELLED)return SDFS_CANCELLED;
    return n?SDFS_INVALID:0;
}
static int random_bytes(struct SdfsEncryptedV2* v,void* out,sdfs_size n) {
    return cr(sdfs_crypto_random(v->hooks.random,v->hooks.random_context,out,n));
}
static int fault(struct SdfsEncryptedV2* v,int error) { v->poisoned=1;v->error=error;return error; }
static int enter(struct SdfsEncryptedV2* v) {
    if(!v)return SDFS_INVALID;
    if(v->busy)return SDFS_BUSY;
    if(v->poisoned)return SDFS_LOCKED;
    v->busy=1;return 0;
}
static int physical_readonly(struct SdfsEncryptedV2* v) { return !v->physical.write||(v->physical.flags&SDFS_IO_READ_ONLY); }
static int barrier(struct SdfsEncryptedV2* v,int required) {
    if(required&&!v->physical.flush)return SDFS_UNSUPPORTED;
    if((required||v->flush_enabled)&&v->physical.flush&&v->physical.flush(v->physical.context))return fault(v,SDFS_IO);
    return 0;
}
static const unsigned char* epoch_key(struct SdfsEncryptedV2* v,sdfs_u64 epoch) {
    if(epoch==v->epoch)return v->dak;
    if(v->phase==SDFS_RESET_CONVERT&&epoch==v->old_epoch)return v->old_dak;
    return 0;
}
static void update_flags(struct SdfsEncryptedV2* v) {
    v->info.flags=0;
    if(!v->flush_enabled)v->info.flags|=SDFS_ENCRYPTED_INFO_NO_FLUSH;
    if(physical_readonly(v))v->info.flags|=SDFS_ENCRYPTED_INFO_READ_ONLY;
    if(v->phase)v->info.flags|=SDFS_ENCRYPTED_INFO_ROTATING|SDFS_ENCRYPTED_INFO_READ_ONLY;
    if(v->pending)v->info.flags|=SDFS_ENCRYPTED_INFO_REPLAY;
    if(!physical_readonly(v)&&v->physical.flush&&v->hooks.random)v->info.flags|=SDFS_ENCRYPTED_INFO_CAN_RESET;
    v->logical.flags=v->physical.flags;
    if(physical_readonly(v)||v->phase||v->poisoned)v->logical.flags|=SDFS_IO_READ_ONLY;
}
static int header_valid(const unsigned char* h,const struct SdfsIo* io) {
    sdfs_u32 n=u32(h+56),phase=u32(h+PHASE);
    sdfs_u64 total=sectors(io)/8;
    if(memcmp(h,SDFS_ENCRYPTED_MAGIC,8)||u32(h+8)!=2||u32(h+12)!=HSIZE||u32(h+16)!=9||
       u32(h+20)!=4096||u64(h+24)!=sectors(io)||!u64(h+32)||zero(h+40,16)||n>255||
       !valid_rounds(u32(h+60))||phase>SDFS_RESET_FINALIZE||!u64(h+EPOCH)||u64(h+CURSOR)>total||
       !zero(h+64+n,256-n)||!zero(h+440,8)||!zero(h+H_RESERVED+4,HTAG-H_RESERVED-4)||
       u32(h+H_RESERVED)!=header_crc(h))return 0;
    for(unsigned i=0;i<n;i++)if(!h[64+i])return 0;
    if(phase==SDFS_RESET_CONVERT){if(!u64(h+OLD_EPOCH)||u64(h+OLD_EPOCH)>=u64(h+EPOCH))return 0;}
    else if(u64(h+OLD_EPOCH)||!zero(h+OLD_SALT,H_SALT-OLD_SALT))return 0;
    if(!phase&&u64(h+CURSOR))return 0;
    if(phase==SDFS_RESET_FINALIZE&&u64(h+CURSOR)!=total)return 0;
    return 1;
}
static int header_auth(struct SdfsEncryptedV2* v,unsigned char* h,int seal) {
    unsigned char key[32],info[40]="SDFS-HDR-V2";
    memcpy(info+16,h+40,16);memcpy(info+32,h+32,8);
    int rc=cr(sdfs_crypto_hkdf_sha256(v->dak,32,h+H_SALT,32,info,sizeof(info),key,32));
    sdfs_u32 crc=u32(h+H_RESERVED);w32(h+H_RESERVED,0);
    if(!rc)rc=cr(seal?sdfs_crypto_seal(key,nonce0,h,HTAG,0,0,h+HTAG):sdfs_crypto_open(key,nonce0,h,HTAG,0,0,h+HTAG));
    w32(h+H_RESERVED,seal&&!rc?header_crc(h):crc);
    sdfs_crypto_wipe(key,sizeof(key));return rc;
}
static void wrap_binding(const unsigned char* h,unsigned char binding[320]) {
    memcpy(binding,h,320);memset(binding+32,0,8);
}
static void decode_wrap(const unsigned char* h,struct SdfsCryptoWrappedKey* w) {
    memset(w,0,sizeof(*w));w->rounds=u32(h+60);memcpy(w->salt,h+WSALT,32);memcpy(w->nonce,h+WNONCE,12);
    memcpy(w->ciphertext,h+WDATA,32);memcpy(w->tag,h+WTAG,16);
}
static void encode_wrap(unsigned char* h,const struct SdfsCryptoWrappedKey* w) {
    memcpy(h+WSALT,w->salt,32);memcpy(h+WNONCE,w->nonce,12);memcpy(h+WDATA,w->ciphertext,32);memcpy(h+WTAG,w->tag,16);
}
static int old_key_wrap(struct SdfsEncryptedV2* v,unsigned char* h,int seal) {
    unsigned char key[32],binding[48]="SDFS-OLD-V2";
    memcpy(binding+16,v->info.uuid,16);w64(binding+32,v->epoch);w64(binding+40,v->old_epoch);
    int rc=0;
    if(seal){rc=random_bytes(v,h+OLD_SALT,32);if(!rc)rc=random_bytes(v,h+OLD_NONCE,12);memcpy(h+OLD_DATA,v->old_dak,32);}
    if(!rc)rc=cr(sdfs_crypto_hkdf_sha256(v->dak,32,h+OLD_SALT,32,binding,sizeof(binding),key,32));
    if(!rc)rc=cr(seal?sdfs_crypto_seal(key,h+OLD_NONCE,binding,sizeof(binding),h+OLD_DATA,32,h+OLD_TAG):
                     sdfs_crypto_open(key,h+OLD_NONCE,binding,sizeof(binding),h+OLD_DATA,32,h+OLD_TAG));
    if(!rc&&!seal)memcpy(v->old_dak,h+OLD_DATA,32);
    sdfs_crypto_wipe(key,sizeof(key));return rc;
}
static void import_header(struct SdfsEncryptedV2* v,const unsigned char* h) {
    v->info.version=2;v->info.generation=u64(h+32);v->info.logical_sector_count=u64(h+24);
    memcpy(v->info.uuid,h+40,16);memcpy(v->info.label,h+64,256);
    v->epoch=u64(h+EPOCH);v->old_epoch=u64(h+OLD_EPOCH);v->cursor=u64(h+CURSOR);v->phase=u32(h+PHASE);
    update_flags(v);
}
static int make_header(struct SdfsEncryptedV2* v,const void* password,sdfs_size length,sdfs_u32 rounds,sdfs_u64 generation) {
    unsigned char* h=v->header,binding[320];struct SdfsCryptoWrappedKey w;
    unsigned n=0;while(n<255&&v->info.label[n])n++;
    memset(h,0,HSIZE);memcpy(h,SDFS_ENCRYPTED_MAGIC,8);w32(h+8,2);w32(h+12,HSIZE);w32(h+16,9);w32(h+20,4096);
    w64(h+24,v->logical.sector_count);w64(h+32,generation);memcpy(h+40,v->info.uuid,16);w32(h+56,n);w32(h+60,rounds);
    memcpy(h+64,v->info.label,n);w32(h+PHASE,v->phase);w64(h+EPOCH,v->epoch);w64(h+OLD_EPOCH,v->old_epoch);w64(h+CURSOR,v->cursor);
    wrap_binding(h,binding);
    int rc=cr(sdfs_crypto_wrap_dak(v->dak,password,length,rounds,binding,sizeof(binding),v->hooks.random,v->hooks.random_context,
                                 v->hooks.progress,v->hooks.progress_context,&w));
    if(!rc)encode_wrap(h,&w);
    if(!rc&&v->phase==SDFS_RESET_CONVERT)rc=old_key_wrap(v,h,1);
    if(!rc)rc=random_bytes(v,h+H_SALT,32);
    if(!rc)rc=header_auth(v,h,1);
    sdfs_crypto_wipe(binding,sizeof(binding));sdfs_crypto_wipe(&w,sizeof(w));return rc;
}
static int install_header(struct SdfsEncryptedV2* v,unsigned slot,int required) {
    if(v->physical.write(v->physical.context,slot*8,8,v->header))return fault(v,SDFS_IO);
    int rc=barrier(v,required);if(rc)return rc;
    if(v->physical.read(v->physical.context,slot*8,8,v->scratch))return fault(v,SDFS_IO);
    if(memcmp(v->header,v->scratch,HSIZE)||header_auth(v,v->scratch,0))return fault(v,SDFS_AUTH);
    v->active_slot=slot;v->info.generation=u64(v->header+32);return 0;
}
static int checkpoint(struct SdfsEncryptedV2* v,int both) {
    if(v->info.generation==MAX64)return SDFS_RANGE;
    w64(v->header+32,v->info.generation+1);w32(v->header+PHASE,v->phase);
    w64(v->header+EPOCH,v->epoch);w64(v->header+OLD_EPOCH,v->old_epoch);w64(v->header+CURSOR,v->cursor);
    if(v->phase!=SDFS_RESET_CONVERT)memset(v->header+OLD_SALT,0,H_SALT-OLD_SALT);
    int rc=random_bytes(v,v->header+H_SALT,32);
    if(!rc)rc=header_auth(v,v->header,1);
    unsigned first=v->active_slot^1U;
    if(!rc)rc=install_header(v,first,1);
    if(!rc&&both)rc=install_header(v,first^1U,1);
    if(rc)return fault(v,rc);
    update_flags(v);return 0;
}
static int record_key(struct SdfsEncryptedV2* v,const unsigned char* r,unsigned char key[32]) {
    const unsigned char* dak=epoch_key(v,u64(r+REPOCH));unsigned char info[40]="SDFS-REC-V2";
    if(!dak)return SDFS_AUTH;
    memcpy(info+16,v->info.uuid,16);memcpy(info+32,r+16,8);
    return cr(sdfs_crypto_hkdf_sha256(dak,32,r+40,32,info,sizeof(info),key,32));
}
static int verify_record(struct SdfsEncryptedV2* v,sdfs_u64 block,const unsigned char* r) {
    unsigned char meta[512],key[32];
    if(memcmp(r,rmagic,8)||u32(r+8)!=2||u32(r+12)!=512||u64(r+16)!=block||
       memcmp(r+24,v->info.uuid,16)||!u64(r+RGEN)||!zero(r+104,408))return SDFS_AUTH;
    memcpy(meta,r,512);memset(meta+RTAG,0,16);memcpy(v->plain,r+512,4096);
    int rc=record_key(v,r,key);
    if(!rc)rc=cr(sdfs_crypto_open(key,nonce0,meta,512,v->plain,4096,r+RTAG));
    if(rc)sdfs_crypto_wipe(v->plain,sizeof(v->plain));
    sdfs_crypto_wipe(key,sizeof(key));return rc;
}
static int seal_record(struct SdfsEncryptedV2* v,sdfs_u64 block,sdfs_u64 generation) {
    unsigned char* r=v->record,key[32],tag[16];
    memset(r,0,512);memcpy(r,rmagic,8);w32(r+8,2);w32(r+12,512);w64(r+16,block);
    memcpy(r+24,v->info.uuid,16);w64(r+RGEN,generation);w64(r+REPOCH,v->epoch);memcpy(r+512,v->plain,4096);
    int rc=random_bytes(v,r+40,32);
    if(!rc)rc=record_key(v,r,key);
    if(!rc)rc=cr(sdfs_crypto_seal(key,nonce0,r,512,r+512,4096,tag));
    if(!rc)memcpy(r+RTAG,tag,16);
    sdfs_crypto_wipe(key,sizeof(key));sdfs_crypto_wipe(tag,sizeof(tag));return rc;
}
static int journal_auth(struct SdfsEncryptedV2* v,unsigned char* j,int seal) {
    const unsigned char* dak=epoch_key(v,u64(j+32));unsigned char key[32],info[40]="SDFS-JOURNAL-V2";
    if(!dak)return SDFS_AUTH;
    memcpy(info+16,v->info.uuid,16);memcpy(info+32,j+16,8);
    int rc=cr(sdfs_crypto_hkdf_sha256(dak,32,j+88,32,info,sizeof(info),key,32));
    if(!rc)rc=cr(seal?sdfs_crypto_seal(key,nonce0,j,JTAG,0,0,j+JTAG):sdfs_crypto_open(key,nonce0,j,JTAG,0,0,j+JTAG));
    sdfs_crypto_wipe(key,sizeof(key));return rc;
}
static int valid_journal(struct SdfsEncryptedV2* v,unsigned char* j) {
    if(memcmp(j,jmagic,8)||u32(j+8)!=2||u32(j+12)>1||!u64(j+16)||memcmp(j+40,v->info.uuid,16)||
       !zero(j+120,JTAG-120))return 0;
    if(u32(j+12)){if(u64(j+24)>=v->logical.sector_count/8||!u64(j+56)||!epoch_key(v,u64(j+64)))return 0;}
    else if(u64(j+24)||!zero(j+56,32))return 0;
    return !journal_auth(v,j,0);
}
static int load_journal(struct SdfsEncryptedV2* v) {
    int good[2];
    for(unsigned i=0;i<2;i++){
        if(v->physical.read(v->physical.context,JSTATE+i,1,v->journal[i]))return SDFS_IO;
        good[i]=valid_journal(v,v->journal[i]);
    }
    if(!good[0]&&!good[1])return SDFS_AUTH;
    unsigned best=good[1]&&(!good[0]||u64(v->journal[1]+16)>u64(v->journal[0]+16));
    if(good[0]&&good[1]&&u64(v->journal[0]+16)==u64(v->journal[1]+16)&&memcmp(v->journal[0],v->journal[1],512))return SDFS_AUTH;
    /* Home writes happen only after a pending descriptor is published, and the
       redo payload is never reused before the following idle descriptor. A
       pending descriptor whose redo does not authenticate therefore names an
       unacknowledged store (reordered by a drive without barriers, or redo
       media damage): its home record is old, new, or individually failing
       verify_record. Fall back to the older idle descriptor rather than
       refusing to unlock the whole volume. Never fall back to a pending one. */
    for(unsigned retry=0;;retry=1){
        unsigned char* j=v->journal[best];v->journal_slot=best;v->journal_generation=u64(j+16);
        v->pending=u32(j+12);v->pending_block=u64(j+24);
        if(!v->pending)break;
        if(v->physical.read(v->physical.context,JPAYLOAD,9,v->redo))return SDFS_IO;
        int rc=u64(v->redo+RGEN)!=u64(j+56)||u64(v->redo+REPOCH)!=u64(j+64)||memcmp(v->redo+RTAG,j+72,16)?
            SDFS_AUTH:verify_record(v,v->pending_block,v->redo);
        if(!rc)break;
        if(rc!=SDFS_AUTH||retry||!good[best^1U]||u32(v->journal[best^1U]+12))return rc;
        best^=1U;
    }
    update_flags(v);return 0;
}
static int publish_journal(struct SdfsEncryptedV2* v,int pending,sdfs_u64 block,int required) {
    if(v->journal_generation==MAX64)return SDFS_RANGE;
    unsigned slot=v->journal_slot^1U;unsigned char* j=v->journal[slot];
    memset(j,0,512);memcpy(j,jmagic,8);w32(j+8,2);w32(j+12,pending!=0);
    w64(j+16,v->journal_generation+1);w64(j+32,v->epoch);memcpy(j+40,v->info.uuid,16);
    if(pending){w64(j+24,block);w64(j+56,u64(v->redo+RGEN));w64(j+64,u64(v->redo+REPOCH));memcpy(j+72,v->redo+RTAG,16);}
    int rc=random_bytes(v,j+88,32);if(!rc)rc=journal_auth(v,j,1);if(rc)return rc;
    if(v->physical.write(v->physical.context,JSTATE+slot,1,j))return fault(v,SDFS_IO);
    rc=barrier(v,required);if(rc)return rc;
    if(v->physical.read(v->physical.context,JSTATE+slot,1,v->scratch))return fault(v,SDFS_IO);
    if(memcmp(j,v->scratch,512)||!valid_journal(v,v->scratch))return fault(v,SDFS_AUTH);
    v->journal_slot=slot;v->journal_generation=u64(j+16);v->pending=pending!=0;v->pending_block=pending?block:0;
    update_flags(v);return 0;
}
static int recover_internal(struct SdfsEncryptedV2* v,int required) {
    if(!v->pending)return 0;
    if(physical_readonly(v))return SDFS_READ_ONLY;
    if(required&&!v->physical.flush)return SDFS_UNSUPPORTED;
    if(v->physical.write(v->physical.context,32+v->pending_block*9,9,v->redo))return fault(v,SDFS_IO);
    int rc=barrier(v,required);if(!rc)rc=publish_journal(v,0,0,required);return rc;
}
static int read_record(struct SdfsEncryptedV2* v,sdfs_u64 block) {
    if(v->pending&&v->pending_block==block)memcpy(v->record,v->redo,RSIZE);
    else if(v->physical.read(v->physical.context,32+block*9,9,v->record))return SDFS_IO;
    return verify_record(v,block,v->record);
}
static int store_record(struct SdfsEncryptedV2* v,sdfs_u64 block) {
    int required=v->phase!=0;
    int rc=recover_internal(v,required);if(rc)return rc;
    memcpy(v->redo,v->record,RSIZE);
    if(v->physical.write(v->physical.context,JPAYLOAD,9,v->redo))return fault(v,SDFS_IO);
    rc=barrier(v,required);
    if(!rc)rc=publish_journal(v,1,block,required);
    if(!rc)rc=recover_internal(v,required);
    return rc;
}
static int transfer(struct SdfsEncryptedV2* v,sdfs_u64 sector,sdfs_u32 count,void* buffer,int write) {
    int rc=enter(v);if(rc)return rc;
    if(sector>v->logical.sector_count||count>v->logical.sector_count-sector||(sdfs_u64)count*512>(sdfs_size)-1||(count&&!buffer)){
        v->busy=0;return SDFS_RANGE;
    }
    sdfs_size bytes=(sdfs_size)count*512;unsigned char* p=buffer;
    if(write&&(physical_readonly(v)||v->phase))rc=SDFS_READ_ONLY;
    else if(write&&!v->hooks.random)rc=SDFS_ENTROPY;
    if(!rc&&write)rc=recover_internal(v,0);
    while(!rc&&count){
        sdfs_u64 block=sector/8;unsigned offset=(unsigned)(sector%8),n=8-offset;if(n>count)n=count;
        rc=read_record(v,block);if(rc)break;
        if(write){
            sdfs_u64 generation=u64(v->record+RGEN);if(generation==MAX64){rc=SDFS_RANGE;break;}
            memcpy(v->plain+offset*512,p,n*512);rc=seal_record(v,block,generation+1);
            if(!rc)rc=store_record(v,block);
        }else memcpy(p,v->plain+offset*512,n*512);
        p+=n*512;sector+=n;count-=n;
    }
    if(rc&&!write&&bytes)sdfs_crypto_wipe(buffer,bytes);
    sdfs_crypto_wipe(v->plain,sizeof(v->plain));v->busy=0;return rc;
}
static int read_logical(void* p,sdfs_u64 s,sdfs_u32 n,void* d){return transfer(p,s,n,d,0);}
static int write_logical(void* p,sdfs_u64 s,sdfs_u32 n,const void* d){return transfer(p,s,n,(void*)d,1);}
static int flush_logical(void* p){struct SdfsEncryptedV2* v=p;int rc=enter(v);if(rc)return rc;rc=v->flush_enabled?barrier(v,0):SDFS_UNSUPPORTED;v->busy=0;return rc;}
static void* allocate(void* p,sdfs_size n){struct SdfsEncryptedV2* v=p;return v->physical.alloc(v->physical.context,n);}
static void release(void* p,void* d){struct SdfsEncryptedV2* v=p;v->physical.free(v->physical.context,d);}
static struct SdfsEncryptedV2* create(const struct SdfsIo* io,const struct SdfsEncryptedHooks* hooks){
    struct SdfsEncryptedV2* v=io->alloc(io->context,sizeof(*v));if(!v)return 0;
    memset(v,0,sizeof(*v));v->physical=*io;if(hooks)v->hooks=*hooks;v->flush_enabled=io->flush!=0;
    v->logical=(struct SdfsIo){v,sectors(io),io->flags,read_logical,write_logical,io->flush?flush_logical:0,allocate,release};
    return v;
}
void sdfs_v2_close(struct SdfsEncryptedV2* v){if(!v||v->busy)return;struct SdfsIo io=v->physical;sdfs_crypto_wipe(v,sizeof(*v));io.free(io.context,v);}
const struct SdfsIo* sdfs_v2_io(struct SdfsEncryptedV2* v){return v?&v->logical:0;}
int sdfs_v2_info(struct SdfsEncryptedV2* v,struct SdfsEncryptedInfo* out){
    if(!out)return SDFS_INVALID;
    int rc=enter(v);if(rc)return rc;update_flags(v);*out=v->info;v->busy=0;return 0;
}
int sdfs_v2_flush_mode(struct SdfsEncryptedV2* v,int enabled){
    int rc=enter(v);if(rc)return rc;
    if(enabled&&!v->physical.flush)rc=SDFS_UNSUPPORTED;
    else{v->flush_enabled=enabled!=0;v->logical.flush=enabled?flush_logical:0;update_flags(v);}
    v->busy=0;return rc;
}
int sdfs_v2_probe(const struct SdfsIo* io,struct SdfsEncryptedInfo* out){
    if(!out||!valid_io(io))return SDFS_INVALID;
    memset(out,0,sizeof(*out));
    struct SdfsEncryptedV2* v=create(io,0);if(!v)return SDFS_NO_MEMORY;
    int rc=0,good[2];
    if(io->read(io->context,0,8,v->header)||io->read(io->context,8,8,v->scratch)){rc=SDFS_IO;goto done;}
    good[0]=header_valid(v->header,io);good[1]=header_valid(v->scratch,io);
    if(!good[0]&&!good[1]){rc=SDFS_AUTH;goto done;}
    import_header(v,good[1]&&(!good[0]||u64(v->scratch+32)>u64(v->header+32))?v->scratch:v->header);
    *out=v->info;out->flags|=SDFS_ENCRYPTED_INFO_UNVERIFIED;
done:sdfs_v2_close(v);return rc;
}
int sdfs_v2_open(const struct SdfsIo* io,const void* password,sdfs_size length,const struct SdfsEncryptedHooks* hooks,struct SdfsEncryptedV2** out){
    if(!out)return SDFS_INVALID;
    *out=0;
    if(!valid_io(io)||!valid_password(password,length))return SDFS_INVALID;
    struct SdfsEncryptedV2* v=create(io,hooks);if(!v)return SDFS_NO_MEMORY;
    int rc=SDFS_IO,good[2],unlocked=-1;unsigned char* headers[2]={v->header,v->scratch};
    if(io->read(io->context,0,8,headers[0])||io->read(io->context,8,8,headers[1]))goto fail;
    good[0]=header_valid(headers[0],io);good[1]=header_valid(headers[1],io);
    if(!good[0]&&!good[1]){rc=SDFS_AUTH;goto fail;}
    unsigned first=good[1]&&(!good[0]||u64(headers[1]+32)>u64(headers[0]+32));
    for(unsigned i=0;i<2;i++){
        unsigned slot=first^i;struct SdfsCryptoWrappedKey w;unsigned char binding[320];
        if(!good[slot])continue;
        decode_wrap(headers[slot],&w);wrap_binding(headers[slot],binding);
        rc=cr(sdfs_crypto_unwrap_dak(&w,password,length,binding,sizeof(binding),v->hooks.progress,v->hooks.progress_context,v->dak));
        sdfs_crypto_wipe(&w,sizeof(w));sdfs_crypto_wipe(binding,sizeof(binding));
        if(rc==SDFS_CANCELLED)goto fail;
        if(!rc&&!header_auth(v,headers[slot],0)){unlocked=(int)slot;break;}
    }
    if(unlocked<0){rc=SDFS_LOCKED;goto fail;}
    unsigned best=(unsigned)unlocked,other=best^1U;
    if(good[other]){
        int authenticated=!header_auth(v,headers[other],0);
        if(authenticated){
            if(memcmp(headers[best]+40,headers[other]+40,16)||u64(headers[best]+EPOCH)!=u64(headers[other]+EPOCH)){rc=SDFS_AUTH;goto fail;}
            if(u64(headers[other]+32)>u64(headers[best]+32))best=other;
            else if(u64(headers[other]+32)==u64(headers[best]+32)&&memcmp(headers[best],headers[other],HSIZE)){rc=SDFS_AUTH;goto fail;}
        }else if(u64(headers[other]+EPOCH)>u64(headers[best]+EPOCH)){rc=SDFS_LOCKED;goto fail;}
    }
    if(memcmp(headers[best]+WSALT,headers[unlocked]+WSALT,PHASE-WSALT)){rc=SDFS_LOCKED;goto fail;}
    if(best)memcpy(v->header,v->scratch,HSIZE);
    v->active_slot=best;import_header(v,v->header);
    if(v->phase==SDFS_RESET_CONVERT){memcpy(v->scratch,v->header,HSIZE);rc=old_key_wrap(v,v->scratch,0);sdfs_crypto_wipe(v->scratch,sizeof(v->scratch));if(rc)goto fail;}
    rc=load_journal(v);if(rc)goto fail;
    sdfs_crypto_wipe(v->plain,sizeof(v->plain));*out=v;return 0;
fail:sdfs_v2_close(v);return rc;
}
int sdfs_v2_format(const struct SdfsIo* io,const struct SdfsEncryptedFormat* options,const void* password,sdfs_size length,const struct SdfsEncryptedHooks* hooks,struct SdfsEncryptedV2** out){
    if(!out)return SDFS_INVALID;
    *out=0;
    if(!valid_io(io)||!options||zero(options->uuid,16)||!valid_password(password,length))return SDFS_INVALID;
    if((io->flags&SDFS_IO_READ_ONLY)||!io->write)return SDFS_READ_ONLY;
    unsigned n=0;if(options->label){while(n<256&&options->label[n])n++;if(n==256)return SDFS_INVALID;}
    sdfs_u32 rounds=options->rounds?options->rounds:SDFS_CRYPTO_KDF_MIN_ROUNDS;if(!valid_rounds(rounds))return SDFS_INVALID;
    struct SdfsEncryptedV2* v=create(io,hooks);if(!v)return SDFS_NO_MEMORY;
    v->epoch=1;v->info.logical_sector_count=v->logical.sector_count;memcpy(v->info.uuid,options->uuid,16);
    if(n)memcpy(v->info.label,options->label,n);
    int rc=random_bytes(v,v->dak,32);if(!rc)rc=make_header(v,password,length,rounds,1);if(rc)goto fail;
    memset(v->scratch,0,HSIZE);
    for(unsigned i=0;i<4;i++)if(io->write(io->context,i*8,8,v->scratch)){rc=SDFS_IO;goto fail;}
    rc=barrier(v,0);if(rc)goto fail;
    for(sdfs_u64 block=0;block<v->logical.sector_count/8;block++){
        if(v->hooks.progress&&v->hooks.progress(v->hooks.progress_context)){rc=SDFS_CANCELLED;goto fail;}
        memset(v->plain,0,sizeof(v->plain));rc=seal_record(v,block,1);if(rc)goto fail;
        if(io->write(io->context,32+block*9,9,v->record)){rc=SDFS_IO;goto fail;}
    }
    rc=barrier(v,0);if(!rc)rc=publish_journal(v,0,0,0);if(!rc)rc=publish_journal(v,0,0,0);
    if(!rc)rc=install_header(v,0,0);
    if(!rc)rc=install_header(v,1,0);
    if(rc)goto fail;
    import_header(v,v->header);sdfs_crypto_wipe(v->plain,sizeof(v->plain));*out=v;return 0;
fail:sdfs_v2_close(v);return rc;
}
int sdfs_v2_recover(struct SdfsEncryptedV2* v){int rc=enter(v);if(rc)return rc;rc=recover_internal(v,v->phase!=0);v->busy=0;return rc;}
int sdfs_v2_progress(struct SdfsEncryptedV2* v,struct SdfsEncryptedProgress* out){
    if(!v||!out)return SDFS_INVALID;
    if(v->busy)return SDFS_BUSY;
    *out=(struct SdfsEncryptedProgress){v->phase,v->error,v->phase?v->cursor:v->logical.sector_count/8,v->logical.sector_count/8,v->epoch};return 0;
}
int sdfs_v2_rekey(struct SdfsEncryptedV2* v,const void* password,sdfs_size length,sdfs_u32 rounds){
    int rc=enter(v);if(rc)return rc;if(!rounds)rounds=SDFS_CRYPTO_KDF_MIN_ROUNDS;
    if(!valid_password(password,length)||!valid_rounds(rounds))rc=SDFS_INVALID;
    else if(physical_readonly(v)||v->phase)rc=SDFS_READ_ONLY;
    else if(v->info.generation==MAX64)rc=SDFS_RANGE;
    else rc=recover_internal(v,0);
    if(!rc){
        /* Entropy/KDF cancellation before publication must not replace the
           canonical in-memory header with a partially constructed one. */
        memcpy(v->scratch,v->header,HSIZE);
        rc=make_header(v,password,length,rounds,v->info.generation+1);
        if(rc)memcpy(v->header,v->scratch,HSIZE);
        sdfs_crypto_wipe(v->scratch,HSIZE);
    }
    if(!rc){unsigned slot=v->active_slot^1U;rc=install_header(v,slot,0);if(!rc)rc=install_header(v,slot^1U,0);if(rc)rc=fault(v,SDFS_REKEY_UNCERTAIN);}
    v->busy=0;return rc;
}
int sdfs_v2_reset(struct SdfsEncryptedV2* v,const void* password,sdfs_size length,sdfs_u32 rounds){
    int rc=enter(v);if(rc)return rc;if(!rounds)rounds=SDFS_CRYPTO_KDF_MIN_ROUNDS;
    if(!valid_password(password,length)||!valid_rounds(rounds))rc=SDFS_INVALID;
    else if(physical_readonly(v))rc=SDFS_READ_ONLY;
    else if(v->phase)rc=SDFS_BUSY;
    else if(!v->physical.flush)rc=SDFS_UNSUPPORTED;
    else if(v->epoch==MAX64||v->info.generation==MAX64)rc=SDFS_RANGE;
    if(!rc)rc=barrier(v,1);
    if(!rc)rc=recover_internal(v,1);
    if(!rc){
        memcpy(v->old_dak,v->dak,32);v->old_epoch=v->epoch;
        rc=random_bytes(v,v->dak,32);
        if(!rc){v->epoch++;v->phase=SDFS_RESET_CONVERT;v->cursor=0;rc=make_header(v,password,length,rounds,v->info.generation+1);}
        if(!rc){unsigned slot=v->active_slot^1U;rc=install_header(v,slot,1);if(!rc)rc=install_header(v,slot^1U,1);}
        /* Any uncertainty after changing in-memory keys requires reopening;
           never continue logical writes using an ambiguous generation. */
        if(rc)rc=fault(v,SDFS_REKEY_UNCERTAIN);
        update_flags(v);
    }
    v->busy=0;return rc;
}
int sdfs_v2_step(struct SdfsEncryptedV2* v,sdfs_u32 budget){
    int rc=enter(v);if(rc)return rc;
    if(!v->phase){v->busy=0;return 0;}
    if(physical_readonly(v)){v->busy=0;return SDFS_READ_ONLY;}
    if(!v->physical.flush){v->busy=0;return SDFS_UNSUPPORTED;}
    if(!budget)budget=4;
    if(budget>64)budget=64;
    rc=recover_internal(v,1);
    sdfs_u64 total=v->logical.sector_count/8;
    if(!rc&&v->phase==SDFS_RESET_CONVERT){
        while(!rc&&budget--&&v->cursor<total){
            rc=read_record(v,v->cursor);if(rc)break;
            if(u64(v->record+REPOCH)!=v->epoch){
                sdfs_u64 generation=u64(v->record+RGEN);if(generation==MAX64){rc=SDFS_RANGE;break;}
                rc=seal_record(v,v->cursor,generation+1);if(!rc)rc=store_record(v,v->cursor);
            }
            if(!rc)v->cursor++;
        }
        if(!rc)rc=checkpoint(v,0);
        if(!rc&&v->cursor==total){
            /* Remove both old-key journal descriptors before removing the old
               DAK from both header slots. No old DAK is wrapped by the old key. */
            rc=publish_journal(v,0,0,1);if(!rc)rc=publish_journal(v,0,0,1);
            if(!rc){v->phase=SDFS_RESET_FINALIZE;v->old_epoch=0;rc=checkpoint(v,1);}
            if(!rc)sdfs_crypto_wipe(v->old_dak,sizeof(v->old_dak));
        }
    }
    if(!rc&&v->phase==SDFS_RESET_FINALIZE){
        /* Repeating this after interruption completes removal of a surviving
           older header before publishing an idle, writable volume. */
        v->old_epoch=0;rc=checkpoint(v,1);
        if(!rc){sdfs_crypto_wipe(v->old_dak,sizeof(v->old_dak));v->phase=SDFS_RESET_IDLE;v->cursor=0;rc=checkpoint(v,1);}
    }
    if(rc)fault(v,rc);
    sdfs_crypto_wipe(v->plain,sizeof(v->plain));update_flags(v);v->busy=0;return rc;
}
