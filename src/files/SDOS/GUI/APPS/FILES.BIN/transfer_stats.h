#ifndef SDOS_FILES_TRANSFER_STATS_H
#define SDOS_FILES_TRANSFER_STATS_H
struct FilesTransferClock {unsigned long long elapsed_ms;u32 last_tick;int started;};
#define FILES_TRANSFER_BUCKET_MS 100U
#define FILES_TRANSFER_BUCKETS 30U
#define FILES_TRANSFER_WINDOW_MS (FILES_TRANSFER_BUCKET_MS*FILES_TRANSFER_BUCKETS)
struct FilesTransferBucket {unsigned long long bytes,files;};
struct FilesTransferStats {
    struct FilesTransferBucket buckets[FILES_TRANSFER_BUCKETS];
    unsigned long long last_bytes,last_files;
    u32 last_tick,age_ms,phase_ms,index;
    int started;
};

/* Freestanding 32-bit targets have no compiler-provided 64-bit divide helper. */
static unsigned long long files_div64(unsigned long long n,unsigned long long d,unsigned long long* remainder) {
    unsigned long long q=0,r=0;
    if(!d){if(remainder)*remainder=n;return ~0ULL;}
    for(int bit=63;bit>=0;bit--){
        int carry=(int)(r>>63);r=(r<<1)|((n>>bit)&1U);
        if(carry||r>=d){r-=d;q|=1ULL<<bit;}
    }
    if(remainder)*remainder=r;return q;
}
static void files_clock_start(struct FilesTransferClock* c,u32 now){
    *c=(struct FilesTransferClock){.last_tick=now,.started=1};
}
static void files_clock_update(struct FilesTransferClock* c,u32 now){
    if(!c->started){files_clock_start(c,now);return;}
    u32 delta=now-c->last_tick;c->last_tick=now;
    c->elapsed_ms=c->elapsed_ms>~0ULL-delta?~0ULL:c->elapsed_ms+delta;
}
static unsigned long long files_transfer_rate(unsigned long long amount,unsigned long long ms){
    if(!ms)return 0;
    unsigned long long remainder,whole=files_div64(amount,ms,&remainder);
    if(whole>~0ULL/1000U)return ~0ULL;
    whole*=1000U;unsigned fraction=files_ratio(remainder,ms,1000);
    return whole>~0ULL-fraction?~0ULL:whole+fraction;
}
static unsigned long long files_transfer_add(unsigned long long a,unsigned long long b){return a>~0ULL-b?~0ULL:a+b;}
static void files_transfer_start(struct FilesTransferStats* s,u32 now){
    *s=(struct FilesTransferStats){.last_tick=now,.started=1};
}
static void files_transfer_sample(struct FilesTransferStats* s,u32 now,unsigned long long bytes,unsigned long long files){
    if(!s->started)files_transfer_start(s,now);
    if(bytes<s->last_bytes||files<s->last_files){
        files_transfer_start(s,now);s->last_bytes=bytes;s->last_files=files;return;
    }
    unsigned long long added_bytes=bytes-s->last_bytes,added_files=files-s->last_files;
    u32 delta=now-s->last_tick;s->last_tick=now;s->last_bytes=bytes;s->last_files=files;
    s->age_ms=delta>=FILES_TRANSFER_WINDOW_MS-s->age_ms?FILES_TRANSFER_WINDOW_MS:s->age_ms+delta;
    u32 advance=delta/FILES_TRANSFER_BUCKET_MS;
    s->phase_ms+=delta%FILES_TRANSFER_BUCKET_MS;
    if(s->phase_ms>=FILES_TRANSFER_BUCKET_MS){s->phase_ms-=FILES_TRANSFER_BUCKET_MS;advance++;}
    if(advance>=FILES_TRANSFER_BUCKETS){
        for(unsigned i=0;i<FILES_TRANSFER_BUCKETS;i++)s->buckets[i]=(struct FilesTransferBucket){0};
        s->index=(s->index+advance%FILES_TRANSFER_BUCKETS)%FILES_TRANSFER_BUCKETS;
    }else while(advance){
        advance--;
        s->index=(s->index+1U)%FILES_TRANSFER_BUCKETS;s->buckets[s->index]=(struct FilesTransferBucket){0};
    }
    if(!added_bytes&&!added_files)return;
    if(!delta){
        struct FilesTransferBucket* b=&s->buckets[s->index];
        b->bytes=files_transfer_add(b->bytes,added_bytes);b->files=files_transfer_add(b->files,added_files);return;
    }
    /* Spread a coarse callback over its interval, retaining only the newest
       buckets. Work stays bounded even after a long pause or tick wrap. */
    unsigned long long byte_rem,file_rem;
    unsigned long long byte_whole=files_div64(added_bytes,delta,&byte_rem);
    unsigned long long file_whole=files_div64(added_files,delta,&file_rem);
    u32 remaining=delta,span=s->phase_ms,index=s->index;
    for(unsigned i=0;i<FILES_TRANSFER_BUCKETS&&remaining;i++){
        u32 take=remaining<span?remaining:span;remaining-=take;
        /* Remainders and remaining are u32-sized, so these products fit u64. */
        unsigned long long before_bytes=byte_whole*remaining+(byte_rem?files_div64(byte_rem*remaining,delta,0):0);
        unsigned long long before_files=file_whole*remaining+(file_rem?files_div64(file_rem*remaining,delta,0):0);
        struct FilesTransferBucket* b=&s->buckets[index];
        b->bytes=files_transfer_add(b->bytes,added_bytes-before_bytes);
        b->files=files_transfer_add(b->files,added_files-before_files);
        added_bytes=before_bytes;added_files=before_files;
        index=index?index-1U:FILES_TRANSFER_BUCKETS-1U;span=FILES_TRANSFER_BUCKET_MS;
    }
}
static u32 files_transfer_window(const struct FilesTransferStats* s,unsigned long long* bytes,unsigned long long* files){
    *bytes=*files=0;
    for(unsigned i=0;i<FILES_TRANSFER_BUCKETS;i++){
        *bytes=files_transfer_add(*bytes,s->buckets[i].bytes);*files=files_transfer_add(*files,s->buckets[i].files);
    }
    /* Whole buckets give a 2.9-3.0s window; startup uses only observed time. */
    u32 span=(FILES_TRANSFER_BUCKETS-1U)*FILES_TRANSFER_BUCKET_MS+s->phase_ms;
    return s->age_ms<span?s->age_ms:span;
}
static void files_append_u64(char* text,unsigned long long value,usize cap){
    char digits[24];unsigned n=0;
    do{unsigned long long remainder;value=files_div64(value,10,&remainder);digits[n++]=(char)('0'+remainder);}while(value);
    while(n){char ch[2]={digits[--n],0};append_text(text,ch,cap);}
}
static void files_format_duration(unsigned long long seconds,char out[96]){
    /* Approximate calendar units: one month=30 days, one year=365 days. */
    const u32 units[]={31536000U,2592000U,604800U,86400U,3600U,60U,1U};
    const char* labels[]={"y","mo","w","d","h","m","s"};
    unsigned index=0;while(index<6&&seconds<units[index])index++;
    out[0]=0;if(index<2)append_text(out,"~",96);
    unsigned long long remainder,value=files_div64(seconds,units[index],&remainder);
    files_append_u64(out,value,96);append_text(out,labels[index],96);
    if(index<6){
        /* Months have a more useful remainder in days than in weeks. */
        unsigned next=index==1?3:index+1;
        value=files_div64(remainder,units[next],0);
        if(value){append_text(out," ",96);files_append_u64(out,value,96);append_text(out,labels[next],96);}
    }
}
static void files_transfer_speed_text(unsigned long long bytes,unsigned long long ms,char out[96]){
    if(ms<500U){string_copy(out,"Speed: estimating...",96);return;}
    unsigned long long rate=files_transfer_rate(bytes,ms);char size[32];files_format_size(rate,size);
    string_copy(out,"Speed (3s): ",96);append_text(out,size,96);append_text(out,"/s",96);
}
static void files_transfer_eta_text(unsigned long long done,unsigned long long total,unsigned long long rate,char out[96]){
    string_copy(out,"ETA: ",96);
    if(total&&done>=total){append_text(out,"finishing...",96);return;}
    if(!rate||!total){append_text(out,"estimating...",96);return;}
    unsigned long long remainder,seconds=files_div64(total-done,rate,&remainder);
    if(remainder&&seconds!=~0ULL)seconds++;
    char duration[96];files_format_duration(seconds,duration);append_text(out,duration,96);
}
#endif
