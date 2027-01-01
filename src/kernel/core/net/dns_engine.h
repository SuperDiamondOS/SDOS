#ifndef SDOS_DNS_ENGINE_H
#define SDOS_DNS_ENGINE_H
#define DNS_QUERIES 16U
#define DNS_NAME_MAX 254U
enum { DNS_UNUSED, DNS_PENDING, DNS_OK, DNS_FAILED };
struct DnsQuery {
    int token,state;
    char name[DNS_NAME_MAX],canonical[DNS_NAME_MAX];
    u8 server[4],local[4],address[4];
    u16 id,port,references,aliases;
    u32 started,last_sent,expires,used,attempts,alias_ttl;
    int edns;
    u16 type;                               /* 1: A, 28: AAAA */
};
static struct DnsQuery dns_queries[DNS_QUERIES];
static u32 dns_generation;
static void dns_invalidate(void) {
    /* Keep generation monotonic so outstanding handles cannot alias new work. */
    memory_set(dns_queries,0,sizeof(dns_queries));
}
static u32 tcp_now(void);
static void tcp_delay(void);
static int dns_equal(const char* a,const char* b) {
    while(*a&&*a==*b){a++;b++;}return *a==*b;
}
static int dns_normalize(const char* input,char out[DNS_NAME_MAX]) {
    if(!input)return 0;
    usize n=0,label=0;
    while(input[n]) {
        if(n>=DNS_NAME_MAX-1)return 0;
        u8 c=(u8)input[n];if(c>='A'&&c<='Z')c+=32;
        if(c=='.') {if(!label||label>63)return 0;label=0;}
        else {if(c<=32||c>=127||c=='/'||c==':'||c=='\\')return 0;if(++label>63)return 0;}
        out[n++]=(char)c;
    }
    if(n&&out[n-1]=='.')n--;
    else if(!label)return 0;
    out[n]=0;return n!=0;
}
static struct DnsQuery* dns_find(int token) {
    for(unsigned i=0;i<DNS_QUERIES;i++)if(dns_queries[i].token==token&&token>0)return &dns_queries[i];
    return 0;
}
static int dns_begin(const char* host) {
    char name[DNS_NAME_MAX];if(!dns_normalize(host,name))return -1;
    u32 now=tcp_now();struct DnsQuery* available=0;
    for(unsigned i=0;i<DNS_QUERIES;i++) {
        struct DnsQuery* q=&dns_queries[i];
        int same=bytes_equal(q->server,g_net.dns,4)&&bytes_equal(q->local,g_net.ip,4);
        if(q->state&&same&&dns_equal(q->name,name)&&
           (q->state==DNS_PENDING||(int)(q->expires-now)>0)){
            if(q->references==65535)return -2;q->references++;q->used=now;return q->token;
        }
        if(!q->references&&q->state!=DNS_PENDING&&(!available||!q->state||
           (int)(q->used-available->used)<0))available=q;
    }
    if(!available)return -2;
    memory_set(available,0,sizeof(*available));
    dns_generation=(dns_generation+1U)&0x7fffffffU;if(!dns_generation)dns_generation=1;
    available->token=(int)dns_generation;available->state=DNS_PENDING;available->references=1;
    memory_copy(available->name,name,string_length(name)+1);
    memory_copy(available->canonical,name,string_length(name)+1);
    available->alias_ttl=300;available->edns=1;available->type=1;
#ifdef SDOS_IPV6
    if(net_without_ipv4())available->type=28;
#endif
    memory_copy(available->server,g_net.dns,4);memory_copy(available->local,g_net.ip,4);
    /* Random ID and source port (40000-44095, private to DNS), unique among
       pending queries, so off-path replies must guess about 28 bits. */
    for(unsigned tries=0;;tries++) {
        u32 r=net_random32();u16 port=(u16)(40000U+(r&4095U));int busy=0;
        for(unsigned i=0;i<DNS_QUERIES;i++)
            if(&dns_queries[i]!=available&&dns_queries[i].state==DNS_PENDING&&dns_queries[i].port==port)busy=1;
        if(!busy||tries>=64){available->id=(u16)(r>>16);available->port=port;break;}
    }
    available->started=available->used=now;return available->token;
}
static int dns_poll(int token,u8 address[4]) {
    struct DnsQuery* q=dns_find(token);if(!q)return -1;
    if(q->state==DNS_PENDING)return 2;
    if(q->state!=DNS_OK)return -1;
    memory_copy(address,q->address,4);return 0;
}
static void dns_release(int token) {
    struct DnsQuery* q=dns_find(token);if(!q||!q->references)return;
    if(--q->references==0&&q->state==DNS_PENDING)q->state=DNS_UNUSED;
}
static void dns_finish(struct DnsQuery* q,int success,u32 ttl) {
    q->state=success?DNS_OK:DNS_FAILED;
    if(ttl>300U)ttl=300U;
    q->expires=tcp_now()+ttl*1000U;
}
/* The name exists but has no IPv4 address: ask for an IPv6 address, if that helps. */
static void dns_nothing(struct DnsQuery* q) {
#ifdef SDOS_IPV6
    if(q->type==1&&ip6_usable()) {
        q->type=28;q->aliases=0;q->alias_ttl=300;q->attempts=0;q->started=tcp_now();q->id=(u16)net_random32();
        memory_copy(q->canonical,q->name,string_length(q->name)+1);return;
    }
#endif
    dns_finish(q,0,2);
}
/* Compression changes where labels are read, not how many bytes the caller
   consumes. Bound pointer hops so malformed replies cannot trap the poller. */
static int dns_name(const u8* packet,usize size,usize* cursor,char out[DNS_NAME_MAX]) {
    usize pos=*cursor,used=0,end=0;unsigned hops=0,labels=0;
    for(;;) {
        if(pos>=size||++labels>128)return 0;
        unsigned length=packet[pos++];
        if((length&0xc0U)==0xc0U) {
            if(pos>=size||++hops>32)return 0;
            usize target=((length&63U)<<8)|packet[pos++];
            if(!end)end=pos;if(target>=size)return 0;pos=target;continue;
        }
        if(length&0xc0U)return 0;
        if(!length){out[used]=0;*cursor=end?end:pos;return 1;}
        if(pos+length>size||used+length+(used!=0)>=DNS_NAME_MAX)return 0;
        if(used)out[used++]='.';
        for(unsigned i=0;i<length;i++) {
            u8 c=packet[pos++];if(c>='A'&&c<='Z')c+=32;
            if(c<=32||c>=127||c=='.')return 0;out[used++]=(char)c;
        }
    }
}
static void process_dns_udp(const u8* ip,usize length,const u8 source[4],const u8 destination[4]) {
    usize ihl=(ip[0]&15U)*4U;
    if(ihl<20||length<ihl+20||(read_be16(ip+6)&0x3fffU))return;
    const u8* udp=ip+ihl;usize size=read_be16(udp+4);
    if(size<20||size>length-ihl||read_be16(udp)!=53)return;
    if(read_be16(udp+6)&&udp_checksum_ipv4(source,destination,udp,size))return;
    const u8* packet=udp+8;size-=8;
    struct DnsQuery* q=0;
    for(unsigned i=0;i<DNS_QUERIES;i++)if(dns_queries[i].state==DNS_PENDING&&
        dns_queries[i].id==read_be16(packet)&&dns_queries[i].port==read_be16(udp+2)&&
        bytes_equal(dns_queries[i].server,source,4)&&bytes_equal(dns_queries[i].local,destination,4)){
        q=&dns_queries[i];break;
    }
    if(!q)return;
    u16 flags=read_be16(packet+2),answers=read_be16(packet+6);
    if(!(flags&0x8000U)||(flags&0x7800U)||read_be16(packet+4)!=1||answers>64)return;
    usize pos=12;char owner[DNS_NAME_MAX],wanted[DNS_NAME_MAX];
    if(!dns_name(packet,size,&pos,owner)||!dns_equal(owner,q->canonical)||pos+4>size||
       read_be16(packet+pos)!=q->type||read_be16(packet+pos+2)!=1)return;
    pos+=4;
    /* Old resolvers may reject OPT. Retry once without it. Truncation is not
       NXDOMAIN and must not poison the negative cache. */
    if(q->edns&&((flags&15U)==1U||(flags&15U)==4U)){
        q->edns=0;q->attempts=0;return;
    }
    if(flags&0x0200U){dns_finish(q,0,0);return;}
    if(flags&15U){dns_finish(q,0,2);return;}
    usize first=pos;memory_copy(wanted,q->canonical,string_length(q->canonical)+1);u32 ttl=q->alias_ttl;
    for(unsigned aliases=0;aliases<16;aliases++) {
        int followed=0;pos=first;
        for(unsigned i=0;i<answers;i++) {
            if(!dns_name(packet,size,&pos,owner)||pos+10>size)return;
            u16 type=read_be16(packet+pos),cls=read_be16(packet+pos+2),n=read_be16(packet+pos+8);
            u32 life=read_be32(packet+pos+4);pos+=10;if(n>size-pos)return;
            if(cls==1&&dns_equal(owner,wanted)) {
                if(life<ttl)ttl=life;
                if(type==1&&type==q->type&&n==4) {
                    memory_copy(q->address,packet+pos,4);dns_finish(q,q->address[0]<240U,ttl);return;
                }
#ifdef SDOS_IPV6
                if(type==28&&type==q->type&&n==16&&packet[pos]!=0xffU) {
                    ip6_handle(packet+pos,q->address);dns_finish(q,1,ttl);return;
                }
#endif
                if(type==5){usize next=pos;if(!dns_name(packet,size,&next,wanted)||next!=pos+n)return;
                    if(++q->aliases>16){dns_finish(q,0,2);return;}followed=1;break;}
            }
            pos+=n;
        }
        if(!followed){
            if(!dns_equal(wanted,q->canonical)){
                memory_copy(q->canonical,wanted,string_length(wanted)+1);
                q->alias_ttl=ttl;q->attempts=0;return;
            }
            dns_nothing(q);return;
        }
    }
    dns_finish(q,0,2);
}
static void dns_service(void) {
    u32 now=tcp_now();
    for(unsigned i=0;i<DNS_QUERIES;i++) {
        struct DnsQuery* q=&dns_queries[i];if(q->state!=DNS_PENDING)continue;
        if(!bytes_equal(q->local,g_net.ip,4)||!bytes_equal(q->server,g_net.dns,4)||
           (u32)(now-q->started)>=DNS_TIMEOUT_MS){dns_finish(q,0,2);continue;}
        if(q->attempts&&(u32)(now-q->last_sent)<(q->attempts<3?250U:1000U))continue;
        u8 packet[512];memory_set(packet,0,20);usize pos=20,at=0;
        while(q->canonical[at]) {
            usize start=at;while(q->canonical[at]&&q->canonical[at]!='.')at++;
            usize n=at-start;packet[pos++]=(u8)n;memory_copy(packet+pos,q->canonical+start,n);pos+=n;
            if(q->canonical[at])at++;
        }
        packet[pos++]=0;write_be16(packet+pos,q->type);pos+=2;write_be16(packet+pos,1);pos+=2;
        if(q->edns){
            write_be16(packet+18,1);packet[pos++]=0;write_be16(packet+pos,41);pos+=2;
            write_be16(packet+pos,1232);pos+=2;memory_set(packet+pos,0,6);pos+=6;
        }
        write_be16(packet,q->port);write_be16(packet+2,53);write_be16(packet+4,(u16)pos);
        write_be16(packet+8,q->id);write_be16(packet+10,0x100);write_be16(packet+12,1);
        u16 checksum=udp_checksum_ipv4(q->local,q->server,packet,pos);write_be16(packet+6,checksum?checksum:0xffff);
        /* Called inside net_poll: missing ARP or a full TX queue never waits.
           Retries cover both unsent queries and lost queries/replies. */
        (void)send_ipv4_packet(q->server,IP_PROTO_UDP,packet,pos,64);
        q->last_sent=now;q->attempts++;
    }
}
static int dns_resolve_a(const char* host,u8 out_ip[4]) {
    int token=dns_begin(host);if(token<0)return 0;
    for(u32 elapsed=0;elapsed<=DNS_TIMEOUT_MS;elapsed++) {
        net_poll();int rc=dns_poll(token,out_ip);if(rc!=2){dns_release(token);return rc==0;}
        tcp_delay();
    }
    dns_release(token);return 0;
}
#endif
