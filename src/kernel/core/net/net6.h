/* IPv6 beside the IPv4 stack of net.c, for every network card.

   Programs, drivers and the TCP, UDP and DNS engines know addresses of four bytes. An IPv6
   address gets a stand-in for them: 240.x.x.x, a range that no IPv4 network uses. ip6_find() and
   ip6_handle() translate. So a program that only knows IPv4 reaches IPv6 hosts as well.

   Addresses: one fe80:: address, and one for each of up to two prefixes a router announces
   (SLAAC). Their second half is random and new at each start: it does not tell the hardware
   address. Packets are never larger than 1280 bytes for TCP, which every IPv6 network carries.
   Who is not on the same network cannot open connections to this computer. */
#define ETH_TYPE_IPV6 0x86DDU
#define IP_PROTO_ICMP6 58U
#define IP6_PEERS 128U
#define IP6_OWN 3U
#define IP6_NEAR 16U
#define IP6_FOREVER 0xffffffffU
enum { IP6_NONE, IP6_TENTATIVE, IP6_READY };

static struct Ip6Peer { u8 address[16]; u32 used; u32 serial; int valid; } ip6_peers[IP6_PEERS];
static struct Ip6Own { u8 address[16]; u32 life, since; int state, onlink; } ip6_own[IP6_OWN];
static struct Ip6Near { u8 address[16], mac[6]; u32 learned, asked; int valid, waiting; } ip6_near[IP6_NEAR];
static u8 ip6_router[16], ip6_dns[16], ip6_iid[8];
static u32 ip6_router_life, ip6_dns_life, ip6_serial, ip6_second, ip6_solicited, ip6_reported;
static unsigned ip6_solicits, ip6_conflicts;
static int ip6_started;
static const u8 ip6_zero[16];
static const u8 ip6_all_nodes[16]={0xff,2,0,0,0,0,0,0,0,0,0,0,0,0,0,1};
static const u8 ip6_all_routers[16]={0xff,2,0,0,0,0,0,0,0,0,0,0,0,0,0,2};
static const u8 ip6_listeners[16]={0xff,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0x16};

static int ip6_is(const u8 address[4]) { return address[0]==240U; }
static int ip6_is_local(const u8 a[16]) { return a[0]==0xfeU&&(a[1]&0xc0U)==0x80U; }

/* ---- stand-ins ---------------------------------------------------------- */
static struct Ip6Peer* ip6_find(const u8 handle[4]) {
    u32 value=read_be32(handle)&0xffffffU;struct Ip6Peer* p=&ip6_peers[value%IP6_PEERS];
    if(!ip6_is(handle)||!p->valid||p->serial!=value/IP6_PEERS)return 0;
    p->used=tcp_now();return p;
}
static int ip6_known(const u8 address[16],u8 handle[4]) {
    for(unsigned i=0;i<IP6_PEERS;i++)if(ip6_peers[i].valid&&bytes_equal(ip6_peers[i].address,address,16)) {
        ip6_peers[i].used=tcp_now();write_be32(handle,0xf0000000U|(ip6_peers[i].serial*IP6_PEERS+i));return 1;
    }
    return 0;
}
static void ip6_handle(const u8 address[16],u8 handle[4]) {
    if(ip6_known(address,handle))return;
    u32 now=tcp_now();unsigned slot=0;
    for(unsigned i=0;i<IP6_PEERS;i++) {
        if(!ip6_peers[i].valid){slot=i;break;}
        if((u32)(now-ip6_peers[i].used)>(u32)(now-ip6_peers[slot].used))slot=i;
    }
    ip6_serial=(ip6_serial+1U)&0x1ffffU;
    ip6_peers[slot].valid=1;ip6_peers[slot].serial=ip6_serial;ip6_peers[slot].used=now;
    memory_copy(ip6_peers[slot].address,address,16);
    write_be32(handle,0xf0000000U|(ip6_serial*IP6_PEERS+slot));
}

/* ---- text --------------------------------------------------------------- */
/* Also with brackets, as in an URL, and with %zone, which is not needed here. */
static int ip6_parse(const char* text,u8 out[16]) {
    unsigned words=0,gap=99;u16 word[8];int bracket=*text=='[';
    if(bracket)text++;
    if(text[0]==':'){if(text[1]!=':')return 0;}
    while(*text&&*text!=']'&&*text!='%') {
        if(text[0]==':'&&text[1]==':'){if(gap!=99)return 0;gap=words;text+=2;continue;}
        if(words&&gap!=words){if(*text++!=':')return 0;}
        u32 value=0;unsigned digits=0;const char* begin=text;
        for(;;text++) {
            char c=*text;u32 d;
            if(c>='0'&&c<='9')d=(u32)(c-'0');else if(c>='a'&&c<='f')d=(u32)(c-'a')+10U;
            else if(c>='A'&&c<='F')d=(u32)(c-'A')+10U;else break;
            if(++digits>4)return 0;
            value=value<<4|d;
        }
        if(*text=='.') {                        /* ends with an IPv4 address */
            char four[16];u8 v4[4];unsigned n=0;
            while(begin[n]&&begin[n]!=']'&&begin[n]!='%'){if(n==15)return 0;four[n]=begin[n];n++;}
            four[n]=0;if(words>6||!parse_ipv4_string(four,v4))return 0;
            word[words++]=read_be16(v4);word[words++]=read_be16(v4+2);text=begin+n;continue;
        }
        if(!digits||words==8)return 0;
        word[words++]=(u16)value;
    }
    if(*text=='%')while(*text&&*text!=']')text++;
    if(bracket?(*text!=']'||text[1]):*text!=0)return 0;
    if(gap==99?words!=8:words>7)return 0;
    memory_set(out,0,16);
    for(unsigned i=0;i<words;i++)write_be16(out+2U*(i<gap?i:8U-words+i),word[i]);
    return 1;
}
static unsigned ip6_text(const u8 a[16],char* out) {    /* at most 39 characters and a 0 */
    unsigned best=8,length=1,n=0;
    for(unsigned i=0;i<8;i++) {
        unsigned k=i;while(k<8&&!read_be16(a+2*k))k++;
        if(k-i>length){best=i;length=k-i;}
    }
    for(unsigned i=0;i<8;i++) {
        if(i==best){out[n++]=':';if(!i)out[n++]=':';i+=length-1U;continue;}
        u16 w=read_be16(a+2*i);int started=0;
        for(int s=12;s>=0;s-=4){unsigned d=w>>s&15U;if(d||started||!s){out[n++]="0123456789abcdef"[d];started=1;}}
        if(i<7)out[n++]=':';
    }
    out[n]=0;return n;
}
/* IPv4 or IPv6 in numbers. Programs hand a stand-in back as text. */
static int parse_address(const char* text,u8 out[4]) {
    u8 address[16];
    if(parse_ipv4_string(text,out))return out[0]<240U||ip6_find(out)!=0;
    if(!ip6_parse(text,address)||address[0]==0xffU||bytes_equal(address,ip6_zero,16))return 0;
    ip6_handle(address,out);return 1;
}

/* ---- own addresses ------------------------------------------------------ */
static struct Ip6Own* ip6_mine(const u8 address[16]) {
    for(unsigned i=0;i<IP6_OWN;i++)if(ip6_own[i].state&&bytes_equal(ip6_own[i].address,address,16))return &ip6_own[i];
    return 0;
}
/* The Internet can be reached: a router, and an address for it. */
static int ip6_usable(void) {
    return ip6_router_life&&(ip6_own[1].state==IP6_READY||ip6_own[2].state==IP6_READY);
}
static int ip6_neighbour(const u8 address[16]) {
    if(ip6_is_local(address))return 1;
    for(unsigned i=1;i<IP6_OWN;i++)
        if(ip6_own[i].state&&ip6_own[i].onlink&&bytes_equal(ip6_own[i].address,address,8))return 1;
    return 0;
}
static const u8* ip6_source(const u8 to[16]) {
    const u8* other=0;
    if(ip6_is_local(to))return ip6_own[0].state==IP6_READY?ip6_own[0].address:0;
    for(unsigned i=1;i<IP6_OWN;i++)if(ip6_own[i].state==IP6_READY) {
        if(bytes_equal(ip6_own[i].address,to,8))return ip6_own[i].address;
        if(!other||(ip6_own[i].address[0]>>5)==(to[0]>>5))other=ip6_own[i].address;
    }
    return other;
}

/* ---- sending ------------------------------------------------------------ */
static u16 ip6_sum(const u8 from[16],const u8 to[16],u8 proto,const u8* data,usize size) {
    u32 sum=(u32)proto+(u32)size;
    for(unsigned i=0;i<16;i+=2)sum+=(u32)read_be16(from+i)+read_be16(to+i);
    for(usize i=0;i+1<size;i+=2)sum+=read_be16(data+i);
    if(size&1U)sum+=(u32)data[size-1]<<8;
    while(sum>>16)sum=(sum&0xffffU)+(sum>>16);
    return (u16)~sum;
}
static u16 ip6_checksum(const u8 from[4],const u8 to[4],u8 proto,const u8* data,usize size) {
    struct Ip6Peer *t=ip6_find(to),*f=ip6_find(from);
    const u8* source=f?f->address:t?ip6_source(t->address):0;
    return t&&source?ip6_sum(source,t->address,proto,data,size):1;
}
/* packet has 40 free bytes for the header, then size bytes. */
static int ip6_frame(u8* packet,const u8 from[16],const u8 to[16],const u8 mac[6],u8 proto,usize size,u8 hops) {
    memory_set(packet,0,8);packet[0]=0x60;
    write_be16(packet+4,(u16)size);packet[6]=proto;packet[7]=hops;
    memory_copy(packet+8,from,16);memory_copy(packet+24,to,16);
    return send_ethernet_frame(mac,ETH_TYPE_IPV6,packet,40U+size);
}
static int ip6_frame_handles(u8* packet,const u8 from[4],const u8 to[4],const u8 mac[6],u8 proto,usize size) {
    struct Ip6Peer *f=ip6_find(from),*t=ip6_find(to);
    return f&&t&&ip6_frame(packet,f->address,t->address,mac,proto,size,64);
}
static int ip6_icmp(const u8 from[16],const u8 to[16],const u8* mac,const u8* message,usize size,u8 hops) {
    u8 packet[1500],group[6]={0x33,0x33,to[12],to[13],to[14],to[15]};
    if(size>1460U)return 0;
    memory_copy(packet+40,message,size);write_be16(packet+42,0);
    write_be16(packet+42,ip6_sum(from,to,IP_PROTO_ICMP6,packet+40,size));
    return ip6_frame(packet,from,to,mac?mac:group,IP_PROTO_ICMP6,size,hops);
}
static void ip6_group(const u8 address[16],u8 out[16]) {   /* where a neighbour listens to questions about address */
    memory_copy(out,ip6_all_nodes,16);out[11]=1;out[12]=0xff;memory_copy(out+13,address+13,3);
}
static void ip6_ask(const u8 target[16],const u8* from) {  /* from 0: does anybody use this address? */
    u8 message[32]={135},group[16];
    memory_copy(message+8,target,16);message[24]=1;message[25]=1;memory_copy(message+26,g_net.mac,6);
    ip6_group(target,group);(void)ip6_icmp(from?from:ip6_zero,group,0,message,from?32:24,255);
}
/* Tells switches which groups we listen to (MLDv2). */
static void ip6_report(void) {
    u8 packet[40+8+8+20*IP6_OWN];u8* m=packet+48;unsigned count=0;
    const u8* from=ip6_own[0].state==IP6_READY?ip6_own[0].address:ip6_zero;
    u8 mac[6]={0x33,0x33,0,0,0,0x16};
    memory_set(packet,0,sizeof(packet));
    packet[40]=IP_PROTO_ICMP6;packet[42]=5;packet[43]=2;packet[46]=1;   /* router alert */
    m[0]=143;
    for(unsigned i=0;i<IP6_OWN;i++)if(ip6_own[i].state){m[8+20*count]=4;ip6_group(ip6_own[i].address,m+12+20*count);count++;}
    if(!count)return;
    write_be16(m+6,(u16)count);usize size=8U+20U*count;
    write_be16(m+2,ip6_sum(from,ip6_listeners,IP_PROTO_ICMP6,m,size));
    (void)ip6_frame(packet,from,ip6_listeners,mac,0,8U+size,1);
}

/* ---- neighbours ---------------------------------------------------------- */
static struct Ip6Near* ip6_near_slot(const u8 address[16]) {
    struct Ip6Near* oldest=&ip6_near[0];u32 now=tcp_now();
    for(unsigned i=0;i<IP6_NEAR;i++) {
        struct Ip6Near* n=&ip6_near[i];
        if((n->valid||n->waiting)&&bytes_equal(n->address,address,16))return n;
        if(!n->valid&&!n->waiting){oldest=n;continue;}
        if((oldest->valid||oldest->waiting)&&(u32)(now-n->asked)>(u32)(now-oldest->asked))oldest=n;
    }
    memory_set(oldest,0,sizeof(*oldest));memory_copy(oldest->address,address,16);return oldest;
}
static void ip6_learn(const u8 address[16],const u8 mac[6]) {
    struct Ip6Near* n=ip6_near_slot(address);
    memory_copy(n->mac,mac,6);n->valid=1;n->waiting=0;n->learned=n->asked=tcp_now();
}
static int ip6_resolve(const u8 to[4],u8 mac[6],u32 timeout) {
    struct Ip6Peer* p=ip6_find(to);if(!p)return 0;
    const u8* hop=ip6_neighbour(p->address)?p->address:ip6_router_life?ip6_router:0;
    const u8* from=ip6_source(p->address);
    if(!hop||!from)return 0;
    u8 wanted[16],source[16];memory_copy(wanted,hop,16);memory_copy(source,from,16);
    for(u32 i=0;;i++) {
        struct Ip6Near* n=ip6_near_slot(wanted);
        if(n->valid&&(u32)(tcp_now()-n->learned)<60000U){memory_copy(mac,n->mac,6);return 1;}
        if(i%1000U==0){n->valid=0;n->waiting=1;n->asked=tcp_now();ip6_ask(wanted,source);}
        if(i>=timeout)return 0;
        net_poll();drv_delay_us(1000);
    }
}
static int ip6_send(const u8 to[4],u8 proto,const u8* data,usize size,u8 hops) {
    u8 packet[1500],mac[6];
    if(size>1460U||!ip6_resolve(to,mac,net_in_poll?0U:3000U))return 0;
    struct Ip6Peer* p=ip6_find(to);const u8* from=p?ip6_source(p->address):0;if(!from)return 0;
    memory_copy(packet+40,data,size);
    if(proto==IP_PROTO_ICMP) {                      /* net_ping_host() makes an IPv4 question */
        proto=IP_PROTO_ICMP6;packet[40]=128;write_be16(packet+42,0);
        write_be16(packet+42,ip6_sum(from,p->address,proto,packet+40,size));
    }
    return ip6_frame(packet,from,p->address,mac,proto,size,hops);
}

static int ip6_dns_handle(u8 handle[4]) {
    if(!ip6_dns_life)return 0;
    ip6_handle(ip6_dns,handle);return 1;
}
static int ip6_source_handle(const u8 to[4],u8 handle[4]) {
    struct Ip6Peer* p=ip6_find(to);const u8* from=p?ip6_source(p->address):0;if(!from)return 0;
    u8 own[16];memory_copy(own,from,16);ip6_handle(own,handle);return 1;
}

/* ---- receiving ----------------------------------------------------------- */
static void ip6_begin(struct Ip6Own* own) {         /* a new address: first ask whether somebody has it */
    memory_copy(own->address+8,ip6_iid,8);own->state=IP6_TENTATIVE;own->since=tcp_now();
    ip6_report();ip6_ask(own->address,0);
}
static void ip6_conflict(void) {
    if(++ip6_conflicts>3){for(unsigned i=0;i<IP6_OWN;i++)ip6_own[i].state=IP6_NONE;return;}
    write_be32(ip6_iid,net_random32());write_be32(ip6_iid+4,net_random32());
    for(unsigned i=0;i<IP6_OWN;i++)if(ip6_own[i].state)ip6_begin(&ip6_own[i]);
}
static void ip6_advertisement(const u8 from[16],const u8* m,usize size) {
    u32 life=read_be16(m+6);
    if(!ip6_is_local(from)||size<16)return;
    if(!ip6_router_life||bytes_equal(ip6_router,from,16)){memory_copy(ip6_router,from,16);ip6_router_life=life;}
    for(usize at=16;at+8<=size;) {
        const u8* o=m+at;usize length=o[1]*8U;
        if(!length||length>size-at)return;
        at+=length;
        if(o[0]==1)ip6_learn(from,o+2);
        else if(o[0]==25&&length>=24) {
            u32 dns_life=read_be32(o+4);
            if(!ip6_dns_life||bytes_equal(ip6_dns,o+8,16)){memory_copy(ip6_dns,o+8,16);ip6_dns_life=dns_life;}
        } else if(o[0]==3&&length==32&&o[2]==64&&(o[3]&0x40U)&&o[16]!=0xffU&&!ip6_is_local(o+16)) {
            u32 valid=read_be32(o+4);struct Ip6Own* own=0;
            for(unsigned i=IP6_OWN;i-->1;) {
                if(ip6_own[i].state&&bytes_equal(ip6_own[i].address,o+16,8)){own=&ip6_own[i];break;}
                if(!ip6_own[i].state)own=&ip6_own[i];
            }
            if(!own)continue;
            if(!own->state) {
                if(!valid||ip6_conflicts>3)continue;
                memory_copy(own->address,o+16,8);own->life=valid;own->onlink=(o[3]&0x80U)!=0;ip6_begin(own);
            } else {
                /* A forged message must not end an address at once (RFC 4862, 5.5.3). */
                if(valid<7200U&&valid<own->life)valid=own->life<7200U?own->life:7200U;
                own->life=valid;own->onlink=(o[3]&0x80U)!=0;
            }
        }
    }
}
static void ip6_icmp_input(const u8* eth,const u8 from[16],const u8 to[16],const u8* m,usize size,u8 hops) {
    if(size<8||ip6_sum(from,to,IP_PROTO_ICMP6,m,size))return;
    struct Ip6Own* own=ip6_mine(to);
    if(m[0]==128) {
        u8 reply[1460];if(!own||own->state!=IP6_READY||size>sizeof(reply)||bytes_equal(from,ip6_zero,16))return;
        memory_copy(reply,m,size);reply[0]=129;(void)ip6_icmp(to,from,eth+6,reply,size,64);return;
    }
    if(m[0]==129) {
        u8 handle[4];
        if(g_net.ping_waiting&&read_be16(m+4)==g_net.ping_id&&read_be16(m+6)==g_net.ping_expect_seq&&
           ip6_known(from,handle)&&bytes_equal(handle,g_net.ping_expect_ip,4)) {
            g_net.ping_done=g_net.ping_ok=1;g_net.ping_reply_ttl=hops;
        }
        return;
    }
    if(m[0]==130) {
        if((u32)(tcp_now()-ip6_reported)>=1000U){ip6_reported=tcp_now();ip6_report();}
        return;
    }
    if(hops!=255||m[1])return;                      /* the rest must come from this very network */
    if(m[0]==134){ip6_advertisement(from,m,size);return;}
    if((m[0]!=135&&m[0]!=136)||size<24)return;
    own=ip6_mine(m+8);
    if(m[0]==135) {
        int probe=bytes_equal(from,ip6_zero,16);
        if(!own)return;
        if(own->state==IP6_TENTATIVE){if(probe&&!bytes_equal(eth+6,g_net.mac,6))ip6_conflict();return;}
        u8 reply[32]={136,0,0,0,(u8)(probe?0x20:0x60)};
        memory_copy(reply+8,own->address,16);reply[24]=2;reply[25]=1;memory_copy(reply+26,g_net.mac,6);
        (void)ip6_icmp(own->address,probe?ip6_all_nodes:from,probe?0:eth+6,reply,sizeof(reply),255);
        return;
    }
    if(own){if(own->state==IP6_TENTATIVE)ip6_conflict();return;}
    /* As with ARP, only an answer to our own question is believed, and only the first one. */
    for(unsigned i=0;i<IP6_NEAR;i++) {
        struct Ip6Near* n=&ip6_near[i];
        if(!n->waiting||!bytes_equal(n->address,m+8,16)||(u32)(tcp_now()-n->asked)>=ARP_PENDING_MS)continue;
        const u8* mac=size>=32&&m[24]==2&&m[25]==1?m+26:eth+6;
        if(!(mac[0]&1U))ip6_learn(m+8,mac);
        return;
    }
}
/* frame is our own receive buffer: see below. */
static void process_ipv6(const u8* eth,u8* ip,usize length) {
    if(length<40||(ip[0]>>4)!=6||!ip6_started)return;
    usize size=read_be16(ip+4),at=40;u8 next=ip[6],hops=ip[7],from[16],to[16];
    if(size>length-40||ip[8]==0xffU)return;
    memory_copy(from,ip+8,16);memory_copy(to,ip+24,16);length=40+size;
    struct Ip6Own* own=ip6_mine(to);
    if(!own&&to[0]!=0xffU)return;
    for(unsigned n=0;next==0||next==43||next==60;n++) {     /* options we do not need */
        if(n==8||length-at<8)return;
        usize option=(ip[at+1]+1U)*8U;
        if(option>length-at||(next==43&&ip[at+3]))return;
        next=ip[at];at+=option;
    }
    u8* data=ip+at;size=length-at;
    if(next==IP_PROTO_ICMP6){ip6_icmp_input(eth,from,to,data,size,hops);return;}
    if(!own||own->state!=IP6_READY||size<8||bytes_equal(from,ip6_zero,16)||(next!=IP_PROTO_TCP&&next!=IP_PROTO_UDP))return;
    u8 peer[4],local[4];u16 port=read_be16(data+2);
    if(!ip6_known(from,peer)) {
        /* Somebody we have not called: only from this network, and only where a program waits. */
        if(!ip6_neighbour(from))return;
        if(next==IP_PROTO_TCP?size<20||(data[13]&0x17U)!=TCP_FLAG_SYN||!tcp_listener(port):!udp_at_port(port))return;
        ip6_handle(from,peer);
    } else if(next==IP_PROTO_TCP&&size>=20&&(data[13]&0x17U)==TCP_FLAG_SYN&&!ip6_neighbour(from))return;
    if(next==IP_PROTO_UDP) {
        if(!read_be16(data+6)||read_be16(data+4)>size||ip6_sum(from,to,next,data,read_be16(data+4)))return;
        write_be16(data+6,0);                       /* checked */
    }
    /* The engines read IPv4 packets: put such a header in front, over the one that is done. */
    u8* fake=data-20;memory_set(fake,0,20);
    fake[0]=0x45;write_be16(fake+2,(u16)(20+size));fake[8]=hops;fake[9]=next;
    if(next==IP_PROTO_TCP) {
        ip6_handle(to,local);tcp_frame_mac=eth+6;process_tcp(fake,20+size,peer,local);
    } else {
        process_dns_udp(fake,20+size,peer,g_net.ip);
        process_user_udp(fake,20+size,peer,g_net.ip);
    }
}

/* ---- time ---------------------------------------------------------------- */
static void ip6_reset(void) {
    memory_set(ip6_peers,0,sizeof(ip6_peers));memory_set(ip6_own,0,sizeof(ip6_own));memory_set(ip6_near,0,sizeof(ip6_near));
    ip6_router_life=ip6_dns_life=0;ip6_solicits=ip6_conflicts=0;ip6_started=0;
}
static void ip6_service(void) {
#ifdef SDOS_TEST_WITHOUT_IPV6
    return;                     /* host tests that count packets */
#endif
    u32 now=tcp_now();
    if(!ip6_started) {
        ip6_started=1;ip6_second=now;ip6_own[0].life=IP6_FOREVER;
        write_be32(ip6_iid,net_random32());write_be32(ip6_iid+4,net_random32());
        ip6_own[0].address[0]=0xfe;ip6_own[0].address[1]=0x80;ip6_begin(&ip6_own[0]);
        return;
    }
    for(unsigned i=0;i<IP6_OWN;i++)if(ip6_own[i].state==IP6_TENTATIVE&&(u32)(now-ip6_own[i].since)>=1000U) {
        ip6_own[i].state=IP6_READY;ip6_report();
    }
    /* Asks for a router: three times at the start, then now and then in case the cable comes later. */
    if(!ip6_router_life&&ip6_own[0].state==IP6_READY&&(!ip6_solicits||(u32)(now-ip6_solicited)>=(ip6_solicits<3?4000U:15000U))) {
        u8 message[16]={133};message[8]=1;message[9]=1;memory_copy(message+10,g_net.mac,6);
        ip6_solicited=now;if(ip6_solicits<3)ip6_solicits++;
        (void)ip6_icmp(ip6_own[0].address,ip6_all_routers,0,message,sizeof(message),255);
    }
    u32 passed=(u32)(now-ip6_second)/1000U;if(!passed)return;
    ip6_second+=passed*1000U;
    ip6_router_life-=passed<ip6_router_life?passed:ip6_router_life;
    if(ip6_dns_life!=IP6_FOREVER)ip6_dns_life-=passed<ip6_dns_life?passed:ip6_dns_life;
    for(unsigned i=0;i<IP6_OWN;i++)if(ip6_own[i].state&&ip6_own[i].life!=IP6_FOREVER) {
        if(ip6_own[i].life<=passed)ip6_own[i].state=IP6_NONE;else ip6_own[i].life-=passed;
    }
    dns_apply();
}

/* ---- for programs (NET_IPV6_TEXT) ------------------------------------------ */
static usize ip6_line(char* out,usize at,usize size,const char* name,const u8 address[16]) {
    char text[48];unsigned n=ip6_text(address,text);usize label=string_length(name);
    if(at+label+n+2>size)return at;
    memory_copy(out+at,name,label);memory_copy(out+at+label,text,n);
    out[at+label+n]='\n';out[at+label+n+1]=0;return at+label+n+1;
}
/* address: the IPv6 address behind a stand-in. Without one: our own addresses, router and DNS. */
static int ip6_describe(const u8 address[4],char* out,usize size) {
    if(!out||size<48)return NET_TRANSPORT_INVALID;
    out[0]=0;
    if(address) {
        struct Ip6Peer* p=ip6_find(address);if(!p)return NET_TRANSPORT_INVALID;
        ip6_text(p->address,out);return 0;
    }
    usize at=0;
    for(unsigned i=0;i<IP6_OWN;i++)if(ip6_own[i].state==IP6_READY)at=ip6_line(out,at,size,"IPv6: ",ip6_own[i].address);
    if(ip6_router_life)at=ip6_line(out,at,size,"IPv6 gateway: ",ip6_router);
    if(ip6_dns_life)at=ip6_line(out,at,size,"IPv6 DNS: ",ip6_dns);
    return 0;
}
