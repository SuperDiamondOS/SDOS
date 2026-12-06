/* SPDX-License-Identifier: GPL-2.0-or-later
 * Persistent BCM4313 station. Included by scan.c to share the tested RX path.
 */
static void connection_message(struct ScanContext* c,const char* message,int error) {
    c->link.error=error;usize i=0;while(message[i]&&i+1<sizeof(c->link.stage)){c->link.stage[i]=message[i];i++;}c->link.stage[i]=0;
}
static void tx_mac_setup(struct ScanContext* c) {
    /* brcms_b_coreinit/corerev_fifofixup, D11 revision 24. The firmware
       initvals alone do not establish the host's FIFO/retry contracts. */
    static const u16 blocks[6]={9,58,22,14,14,5};u16 start=6;
    for(u16 i=0;i<6;i++) {
        u16 end=(u16)(start+blocks[i]-1),cmd=(u16)(0x8000U|(i<<8));
        write16(c,0x540,cmd);write16(c,0x520,(u16)((start&255)|((end&255)<<8)));
        write16(c,0x52c,(u16)((start>>8)|((end>>8)<<8)));write16(c,0x540,cmd);start=end+1;
    }
    shm(c,0x98,58);shm(c,0x9a,22);shm(c,0x9c,0x0e09);shm(c,0x9e,0x050e);
    const u16 scratch[5]={31,1023,31,7,4};
    for(u32 i=0;i<5;i++){wr(c,0x160,0x20000U+3U+i);wr(c,0x164,scratch[i]);}
    shm(c,0x44,3);shm(c,0x46,2);shm(c,0x80,1);
    write16(c,0x684,0x0212);shm(c,0x10,20); /* conservative long-slot timing */
    write16(c,0x69c,2);
    /* AP WMM parameters match the advertised conservative EDCA contract. */
    for(u32 q=0;q<4;q++) {
        u16 params[16]={0,31,1023,31,3,0,3,0x100};
        params[4]=c->ap?7:3;
        params[5]=read16(c,0x65a)&31;params[6]=params[5]+params[4];
        for(u32 i=0;i<16;i++)shm(c,0x240U+q*32U+i*2U,params[i]);
    }
    shm(c,0x5e,shm_read(c,0x5e)|0x100);
    write16(c,0x688,(read16(c,0x688)&0x0fffU)|4U);
}
static int tx_start(struct ScanContext* c) {
    c->tx_memory=c->api->mem_alloc(8192U+RING_COUNT*16U+RING_COUNT*4096U);
    if(!c->tx_memory)return stage(c,"No memory for transmit DMA",-40);
    c->tx_ring=(struct RxDescriptor*)(((usize)c->tx_memory+8191U)&~8191U);c->tx_buffers=(u8*)(c->tx_ring+RING_COUNT);
    if((usize)c->tx_ring<0x400000U)return stage(c,"TX ring is not in DMA memory",-40);
    zero(c->tx_ring,RING_COUNT*16U+RING_COUNT*4096U);
    wr(c,0x200,0);if(wait_bits(c,0x210,0xf0000000U,0,10000))return stage(c,"TX DMA did not stop",-41);
    wr(c,0x208,0xff0);u32 probe=read32(c,0x208);
    if(probe&~0xff0U)return stage(c,"Invalid TX DMA alignment response",-41);
    c->tx_pointer_base=probe?(u32)(usize)c->tx_ring:0;
    wr(c,0x208,0);wr(c,0x20c,0);wr(c,0x204,0);
    if(probe){wr(c,0x208,(u32)(usize)c->tx_ring);wr(c,0x20c,0x80000000U);}
    wr(c,0x200,0x801U);
    if(!probe){wr(c,0x208,(u32)(usize)c->tx_ring);wr(c,0x20c,0x80000000U);}
    wr(c,0x204,c->tx_pointer_base);
    if(!(read32(c,0x200)&1U) || read32(c,0x208)!=(u32)(usize)c->tx_ring || read32(c,0x20c)!=0x80000000U)
        return stage(c,"TX DMA base/control read-back failed",-41);
    return 0;
}
static void tx_collect(struct ScanContext* c) {
    for(u32 work=0;work<RING_COUNT;work++) {
        u32 status=read32(c,0x170);if(!(status&1) || status==0xffffffffU)break;
        u32 phy=read32(c,0x174);u16 id=(u16)(status>>16);
        c->link.tx_status=status;c->link.tx_phy_status=phy;
        u32 slot=(id>>5)%RING_COUNT;
        if(c->tx_feedback[slot].valid && c->tx_feedback[slot].id==id && !(status&0x60)) {
            u32 attempts=(status>>12)&15;
            if(attempts>1)c->link.tx_retries+=attempts-1;
            if((status&2) && !(status&0x1c) && !(phy>>16))c->link.tx_acked++;
            else c->link.tx_failed++;
            if(c->tx_feedback[slot].valid==2)
                ap_tx_feedback(c,c->tx_feedback[slot].mac,c->tx_feedback[slot].generation,
                               c->tx_feedback[slot].rate,(u16)status,(u16)(phy>>16));
            else wifi_tx_feedback(&c->rates,c->tx_feedback[slot].rate,(u16)status,(u16)(phy>>16));
            c->tx_feedback[slot].valid=0;
        }
    }
    if(!c->ap)c->link.tx_rate_kbps=wifi_rate_kbps(wifi_tx_rate(&c->rates));
}
static int tx_fail(struct ScanContext* c,const char* message,int error) {
    c->tx_error=error;c->link.connected=0;connection_message(c,message,error);
    return stage(c,message,error);
}
static u32 tx_used(const struct ScanContext* c) {
    return (c->tx_producer+RING_COUNT-c->tx_consumer)%RING_COUNT;
}
static int tx_submit(struct ScanContext* c,const u8* frame,usize n,int adaptive,u32 generation) {
    /* Leave one descriptor empty: producer == consumer always means idle.
       The caller owns frame only until this copy into a DMA-owned slot. */
    if(tx_used(c)==RING_COUNT-1U)return 2;
    if(c->ap&&generation&&ap_tx_generation(c,frame+4)!=generation)return 3;
    u32 i=c->tx_producer,next=(i+1)%RING_COUNT;usize size=0;
    u8 rate=adaptive==2?ap_tx_rate(c,frame+4,generation):adaptive?wifi_tx_rate(&c->rates):2;
    u8 fallback=adaptive==2?ap_tx_fallback(c,frame+4,generation):2;
    u32 airtime=0;
    if(adaptive==2) {
        airtime=wifi_tx_airtime_us(rate,n)+wifi_tx_airtime_us(fallback,n);
        u32 pending=0;
        for(u32 q=c->tx_consumer;q!=c->tx_producer;q=(q+1)%RING_COUNT)pending+=c->tx_airtime[q];
        /* Keep slow, already-formatted frames out of the hardware pipeline.
           Software-queued frames get fresh rates when feedback arrives.
           Always allow one frame; control traffic is outside this budget. */
        if(pending&&pending+airtime>AP_TX_PREFILL_US)return 2;
    }
    u16 id=(u16)(((c->frame_id+1U)<<5)&0x7fe0U);
    if(wifi_d11_tx_packet_rates(c->tx_buffers+i*4096,4096,frame,n,(u8)c->link.channel,
                               id>>5,rate,fallback,&size))return -1;
    c->frame_id++;c->tx_airtime[i]=airtime;
    u32 slot=(id>>5)%RING_COUNT;
    c->tx_feedback[slot].id=id;c->tx_feedback[slot].rate=rate;c->tx_feedback[slot].valid=(u8)adaptive;
    c->tx_feedback[slot].generation=generation;
    for(u32 j=0;j<6;j++)c->tx_feedback[slot].mac[j]=frame[4+j];
    c->tx_ring[i]=(struct RxDescriptor){0xe0000000U|(i==RING_COUNT-1?0x10000000U:0),size,(u32)(usize)(c->tx_buffers+i*4096),0x80000000U};
    if(!tx_used(c))c->tx_progress_since=c->api->uptime_ms?c->api->uptime_ms():0;
    c->tx_producer=next;c->link.tx_submitted++;
    __asm__ volatile("":::"memory");wr(c,0x204,c->tx_pointer_base+next*16);
    return 0;
}
static int tx_service(struct ScanContext* c) {
    if(c->tx_error)return c->tx_error;
    if(!c->tx_ring||c->tx_stopping)return 0;
    tx_collect(c);
    u32 status=read32(c,0x210),err=read32(c,0x214);
    if(status==0xffffffffU || (err&0xf0000000U))
        return tx_fail(c,"Transmit DMA bus/descriptor error",-42);
    /* D11 status0 CurrDescr is the first descriptor not yet transmitted.
       Never free a slot from an ACK alone, or trust a cursor beyond txout. */
    u32 offset=((status&0x1fffU)-c->tx_pointer_base)&0x1fffU;
    if((offset&15U) || offset/16U>=RING_COUNT)
        return tx_fail(c,"Invalid transmit DMA cursor",-42);
    u32 current=offset/16U,done=(current+RING_COUNT-c->tx_consumer)%RING_COUNT;
    if(done>tx_used(c))return tx_fail(c,"Transmit DMA cursor passed owned descriptors",-42);
    u32 now=c->api->uptime_ms?c->api->uptime_ms():0;
    if(done) {
        __asm__ volatile("":::"memory");
        c->tx_consumer=current;c->link.tx_completed+=done;c->tx_progress_since=now;
    /* A full ring or short contention interval is not a failed link. */
    } else if(tx_used(c) && c->api->uptime_ms && (u32)(now-c->tx_progress_since)>=TX_STALL_MS) {
        return tx_fail(c,"Transmit DMA stalled",-43);
    }
    /* Bounded work, no sleeping: send, receive and status all drive backlog. */
    for(u32 work=0;work<RING_COUNT-1U && c->tx_backlog_count && tx_used(c)<RING_COUNT-1U;work++) {
        u32 head=c->tx_backlog_head;
        int rc=tx_submit(c,c->tx_backlog[head].frame,c->tx_backlog[head].size,
                         c->tx_backlog[head].adaptive,c->tx_backlog[head].generation);
        if(rc==2)break;
        if(rc&&rc!=3)
            return tx_fail(c,"Invalid queued transmit frame",-42);
        c->tx_backlog_head=(head+1U)%TX_BACKLOG_COUNT;c->tx_backlog_count--;
    }
    return 0;
}
static int tx_drain(struct ScanContext* c) {
    /* Only initial authentication/association uses this synchronous path.
       Receive-side replies must use the copied nonblocking queue below. */
    for(u32 polls=0;polls<TX_STALL_MS*100U;polls++) {
        if(tx_service(c))return c->tx_error;
        if(!tx_used(c) && !c->tx_backlog_count)return 0;
        delay(c,10);
    }
    return tx_fail(c,"Transmit DMA drain timed out",-43);
}
static int tx_enqueue(struct ScanContext* c,const u8* frame,usize n,int adaptive,int control) {
    if(!frame || n<24 || n>TX_FRAME_BYTES)return -1;
    u32 generation=c->ap&&(frame[0]&0x0c)==8?ap_tx_generation(c,frame+4):0;
    if(adaptive==2&&!generation)return -1;
    if(!c->tx_backlog_count && tx_used(c)<RING_COUNT-1U) {
        int rc=tx_submit(c,frame,n,adaptive,generation);if(rc!=2)return rc;
    }
    u32 limit=control?TX_BACKLOG_COUNT:TX_DATA_BACKLOG_COUNT;
    if(c->tx_backlog_count>=limit)return 2;
    u32 tail=(c->tx_backlog_head+c->tx_backlog_count)%TX_BACKLOG_COUNT;
    for(usize i=0;i<n;i++)c->tx_backlog[tail].frame[i]=frame[i];
    c->tx_backlog[tail].size=n;c->tx_backlog[tail].adaptive=(u8)adaptive;c->tx_backlog_count++;
    c->tx_backlog[tail].generation=generation;
    return 0;
}
static int tx_prepare(struct ScanContext* c,int control) {
    if(!map(c,D11)||!c->tx_ring)return -1;
    if(read32(c,0x158)&PHY_RF_DISABLED)return tx_fail(c,"Hardware wireless switch disabled TX",-20);
    if(tx_service(c))return c->tx_error;
    u32 limit=control?TX_BACKLOG_COUNT:TX_DATA_BACKLOG_COUNT;
    return c->tx_backlog_count>=limit?2:0;
}
static int transmit_deferred_priority(struct ScanContext* c,const u8* frame,usize n,int control) {
    int rc=tx_prepare(c,control);if(rc)return rc;
    /* FIFO order preserves the CCMP PN order of already-encrypted data.
       Four reserved slots keep data pressure from losing management replies. */
    return tx_enqueue(c,frame,n,c->ap&&!control?2:0,control);
}
static int transmit_deferred(struct ScanContext* c,const u8* frame,usize n) {
    return transmit_deferred_priority(c,frame,n,1);
}
static int transmit_packet(void* p,const u8* frame,usize n,int adaptive) {
    struct ScanContext* c=p;if(!map(c,D11)||!c->tx_ring)return -1;
    if(read32(c,0x158)&PHY_RF_DISABLED)return tx_fail(c,"Hardware wireless switch disabled TX",-20);
    if(tx_service(c))return c->tx_error;
    if(!adaptive) {
        if(tx_drain(c))return c->tx_error;
        int rc=tx_submit(c,frame,n,0,0);return rc?rc:tx_drain(c);
    }
    return tx_enqueue(c,frame,n,1,0);
}
static int transmit(void* p,const u8* frame,usize n) {
    return transmit_packet(p,frame,n,0); /* management and EAPOL stay at 1 Mbps */
}
static usize data_header(struct ScanContext* c,u8* f,const u8 destination[6],u16 type,int qos) {
    usize h=qos?26:24;zero(f,h+8);f[0]=qos?0x88:8;f[1]=1;
    for(u32 i=0;i<6;i++){f[4+i]=c->link.bssid[i];f[10+i]=c->link.mac[i];f[16+i]=destination[i];}
    u16 seq=(u16)((c->data_sequence++&4095)<<4);f[22]=(u8)seq;f[23]=(u8)(seq>>8);
    if(qos)f[24]=1; /* TID 1 maps to the existing background FIFO 0. */
    f[h]=f[h+1]=0xaa;f[h+2]=3;f[h+6]=(u8)(type>>8);f[h+7]=(u8)type;
    return h+8;
}
static int eapol_send(struct ScanContext* c,const u8* data,usize n) {
    u8 frame[320];if(n>256)return -1;data_header(c,frame,c->link.bssid,0x888e,0);
    for(usize i=0;i<n;i++)frame[32+i]=data[i];
    usize size=32+n;
    if(c->link.connected && c->secure && wifi_ccmp_encrypt(c->wpa.ptk+32,frame,&size,sizeof(frame),++c->wpa.tx_pn))return -1;
    int rc=transmit_deferred(c,frame,size);
    if(!rc)c->link.eapol_tx++;
    return rc;
}
static int station_receive(struct ScanContext* c,u8* frame,usize* n) {
    int rc=receive(c,frame,RX_BYTES,n);c->link.rx_frames=c->result->received;
    if(rc<=0)return rc;
    if(*n<24 || !wifi_constant_equal(frame+10,c->link.bssid,6)){c->link.rx_filtered++;return 0;}
    if(!(frame[4]&1) && !wifi_constant_equal(frame+4,c->link.mac,6)){c->link.rx_filtered++;return 0;}
    if((frame[0]==0xc0 || frame[0]==0xa0) && !(frame[1]&0xc7)) {
        c->link.connected=0;connection_message(c,"Access point disconnected this station",-44);
        return stage(c,c->link.stage,-44);
    }
    if(frame[0]==0xd0 && !(frame[1]&0xc7) && *n>=33 && frame[24]==3 && frame[25]==0 &&
       wifi_constant_equal(frame+4,c->link.mac,6) && wifi_constant_equal(frame+16,c->link.bssid,6)) {
        /* Decline ADDBA until a reorder window and Block ACK engine exist.
           Single HT MPDUs and validated A-MSDUs still work without a BA session. */
        u8 reply[33]={0};reply[0]=0xd0;
        for(u32 i=0;i<6;i++){reply[4+i]=c->link.bssid[i];reply[10+i]=c->link.mac[i];reply[16+i]=c->link.bssid[i];}
        u16 seq=(u16)((c->management.sequence++&4095)<<4);reply[22]=(u8)seq;reply[23]=(u8)(seq>>8);
        reply[24]=3;reply[25]=1;reply[26]=frame[26];reply[27]=37; /* REQUEST_DECLINED */
        reply[29]=frame[27]&0x3e;
        if(transmit_deferred(c,reply,sizeof(reply)))return -1;
        return 0;
    }
    if((frame[0]&0x0c)!=8 || (frame[1]&3)!=2)return 0;
    c->link.rx_ap_data++;c->link.last_rx_fc=le16(frame);
    c->link.rx_rate_kbps=c->last_rx_rate;
    if((frame[0]&0x40) || (frame[1]&4) || (frame[22]&15)){c->link.rx_filtered++;return 0;}
    int qos=!!(frame[0]&0x80),htc=qos&&!!(frame[1]&0x80);
    usize h=qos?26:24;
    if(*n<h){c->link.rx_filtered++;return 0;}
    int amsdu=qos&&!!(frame[24]&0x80);
    if(amsdu && (!c->link.ht20 || (frame[4]&1))){c->link.rx_filtered++;return 0;}
    if(htc)h+=4;
    if(*n<h+8){c->link.rx_bad_llc++;return 0;}
    int authenticated=0;
    if(frame[1]&0x40) {
        if(!c->secure||c->wpa.state!=2||htc){c->link.rx_filtered++;return 0;}
        u32 tid=(frame[0]&0x80)?frame[24]&15:16,keyid=frame[h+3]>>6;
        int group=!!(frame[4]&1);
        if(group&&!c->wpa.gtk_valid[keyid])return 0;
        if(!group&&keyid)return 0;
        const u8* key=group?c->wpa.gtk[keyid]:c->wpa.ptk+32;
        u64* pn=group?&c->wpa.group_pn[keyid][tid]:&c->wpa.rx_pn[tid];
        if(wifi_ccmp_decrypt(key,frame,n,pn))return 0;
        authenticated=1;
    }
    if(amsdu) {
        if(!c->link.connected || (c->secure && !authenticated) || wifi_amsdu_validate(frame,*n)) {
            c->link.rx_filtered++;return 0;
        }
        return 1;
    }
    if(frame[h]!=0xaa || frame[h+1]!=0xaa || frame[h+2]!=3 || frame[h+3] || frame[h+4] ||
       (frame[h+5]!=0 && frame[h+5]!=0xf8)){c->link.rx_bad_llc++;return 0;}
    if(frame[h+6]==0x88&&frame[h+7]==0x8e) {
        if(!c->secure || (frame[4]&1))return 0;
        const u8* eapol=frame+h+8;usize en=*n-h-8;
        c->link.eapol_rx++;c->link.last_eapol_bytes=en;
        c->link.last_eapol_version=en?eapol[0]:0;
        c->link.last_eapol_type=en>=2?eapol[1]:0;
        c->link.last_eapol_length=en>=4?((u32)eapol[2]<<8)|eapol[3]:0;
        c->link.last_eapol_descriptor=en>=5?eapol[4]:0;
        c->link.last_eapol_key_info=en>=7?((u32)eapol[5]<<8)|eapol[6]:0;
        u8 reply_data[256];usize rn=0;
        rc=wifi_wpa_receive(&c->wpa,eapol,en,reply_data,&rn);
        c->link.handshake_state=c->wpa.state;c->link.last_eapol_reject=c->wpa.last_reject;
        c->link.eapol_mic_failures=c->wpa.mic_failures;
        if(!rc)c->link.eapol_ignored++;
        if(rc<0){c->link.connected=0;connection_message(c,"WPA2 authenticated key data rejected",-45);return stage(c,c->link.stage,-45);}
        if(rc>0 && eapol_send(c,reply_data,rn))return -1;
        return 0;
    }
    /* For protected connections only CCMP-authenticated data reaches IP.
       decrypt() clears the Protected bit, so remember validation explicitly. */
    if(c->secure && (!authenticated || c->wpa.state!=2))return 0;
    return c->link.connected?1:0;
}
static int start_connection(struct ScanContext* c,const struct WifiConnectRequest* request) {
    int selected=wifi_select_network(c->result->networks,c->result->count,request);
    if(selected<0)return stage(c,"Requested SSID/BSSID/security combination was not found",-46);
    struct WifiScanEntry entry=c->result->networks[selected];
    if(request->legacy)entry.ht_present=0;
    wifi_tx_rates_init(&c->rates,entry.rates,entry.rate_count);
    c->link.tx_rate_kbps=1000;
    if(!entry.network.ssid_length){usize i=0;while(request->ssid[i]&&i<32){entry.network.ssid[i]=request->ssid[i];i++;}entry.network.ssid_length=(u8)i;}
    if(entry.network.channel>11)return stage(c,"TX currently restricted to 2.4 GHz channels 1-11",-47);
    c->link.size=sizeof(c->link);c->link.channel=entry.network.channel;c->secure=!request->open;
    for(u32 i=0;i<6;i++){c->link.bssid[i]=entry.network.bssid[i];c->link.mac[i]=c->info.mac[i];}
    for(u32 i=0;i<33;i++)c->link.ssid[i]=entry.network.ssid[i];
    if(c->secure) {
        u8 nonce[32];progress(c,"Deriving WPA2 key...");
        if(wifi_random(nonce,32))return stage(c,"WPA2 requires a working hardware random source (RDRAND)",-48);
        int error=wifi_wpa_init(&c->wpa,request->password,(const u8*)entry.network.ssid,entry.network.ssid_length,
                               entry.network.bssid,c->info.mac,entry.rsn,entry.rsn_length,nonce);
        wifi_wipe(nonce,32);if(error)return stage(c,"Unsupported RSN cipher/AKM/PMF or invalid WPA2 password",-49);
    }
    if(channel(c,entry.network.channel))return -1;
    wr(c,0x120,MAC_SCAN);if(wait_bits(c,0x128,1,1,10000))return stage(c,"Could not suspend MAC for TX setup",-31);
    progress(c,"Preparing lowest-gain 1 Mbps transmit path...");
    if(wifi_lcn_tx_prepare(&c->info))return stage(c,"TX board/PHY setup is not supported for this adapter",-50);
    tx_mac_setup(c);
    write16(c,0x420,0x20);for(u32 i=0;i<3;i++)write16(c,0x422,le16(c->info.mac+i*2));
    write16(c,0x420,0x23);for(u32 i=0;i<3;i++)write16(c,0x422,le16(entry.network.bssid+i*2));
    if(tx_start(c))return -1;
    wr(c,0x128,1);wr(c,0x120,MAC_SCAN|1);
    struct WifiRadioIo radio={c,channel,receive,transmit,0xffeU,{0}};
    for(u32 i=0;i<6;i++)radio.mac[i]=c->info.mac[i];
    progress(c,"Authenticating and associating with the selected access point...");
    int rc=wifi_connect_begin(&c->management,&radio,&entry,request->password,0);
    for(u32 ms=0;!rc && ms<4000;ms++) {
        if(c->api->read_char_nonblock&&c->api->read_char_nonblock()==27)return stage(c,"Connection cancelled",-17);
        rc=wifi_management_poll(&c->management,ms);delay(c,1000);
    }
    if(rc<=0) {
        c->link.aid=c->management.peer_status;
        if(!c->result->error)stage(c,rc==WIFI_ERROR_REJECTED?"Access point rejected authentication/association":"Authentication/association timed out (inspect TX counters)",-51);
        return -1;
    }
    c->link.aid=c->management.aid;
    c->link.ht20=c->management.ht_enabled;c->link.ht_fallback=c->management.ht_fallback;
    if(c->link.ht20) {
        wifi_tx_rates_ht(&c->rates,c->management.selected.ht_mcs);
        wr(c,0x120,MAC_SCAN);
        if(wait_bits(c,0x128,1,1,10000))return stage(c,"MAC suspend for WMM timing failed",-31);
        const struct WifiScanEntry* peer=&c->management.selected;
        u16 cwmin=(u16)((1U<<peer->qos_cwmin)-1U),cwmax=(u16)((1U<<peer->qos_cwmax)-1U);
        u16 slots=read16(c,0x65a)&cwmin;
        const u16 params[8]={0,cwmin,cwmax,cwmin,peer->qos_aifs,slots,(u16)(slots+peer->qos_aifs),0x100};
        for(u32 i=0;i<8;i++)shm(c,0x240U+i*2U,params[i]);
        wr(c,0x128,1);
    }
    c->link.tx_max_kbps=wifi_tx_max_kbps(&c->rates);
    /* Stop promiscuous scanning BEFORE WPA2. The RX ring should service this
       station, not delay EAPOL behind every nearby AP's traffic. */
    wr(c,0x120,(MAC_SCAN&~0x01100000U)|1U);
    if(c->secure) {
        progress(c,"Associated; waiting for WPA2 four-way handshake...");
        for(u32 ms=0;ms<15000 && (c->wpa.state!=2 || tx_used(c) || c->tx_backlog_count);ms++) {
            if(c->api->read_char_nonblock&&c->api->read_char_nonblock()==27)return stage(c,"Connection cancelled",-17);
            if(!map(c,D11)||tx_service(c))return c->result->error?c->result->error:stage(c,"WPA2 transmit service failed",-52);
            for(u32 work=0;work<32 && c->wpa.state!=2;work++) {
                usize n;u32 before=c->result->received;
                int err=station_receive(c,c->station_frame,&n);
                if(err<0)return c->result->error?c->result->error:stage(c,"WPA2 receive/transmit failed",-52);
                if(c->result->received==before)break;
            }
            /* Some APs need a fresh start after a lost initial M1. Never
               restart an exchange once M1 has been accepted. */
            if(!c->wpa.state && ms && !(ms%1000U) && c->link.eapol_starts<3) {
                const u8 start[4]={2,1,0,0};
                if(eapol_send(c,start,sizeof(start)))return c->result->error?c->result->error:stage(c,"EAPOL-Start transmit failed",-52);
                c->link.eapol_starts++;
            }
            delay(c,1000);
        }
        if(c->wpa.state!=2 || tx_used(c) || c->tx_backlog_count) {
            const char* why=!c->link.eapol_rx?"WPA2 timeout: no EAPOL received from AP; inspect RX diagnostics":
                !c->wpa.state?"WPA2 timeout: EAPOL received but M1 rejected; inspect EAPOL diagnostics":
                c->wpa.mic_failures?"WPA2 timeout: AP key MIC mismatch; verify password/security mode":
                "WPA2 timeout: M2 sent but no valid M3 received";
            return stage(c,why,-53);
        }
    }
    c->link.connected=1;connection_message(c,c->secure?"WPA2-PSK/CCMP authorized; ready for DHCP":"Open network associated; ready for DHCP",0);
    return 0;
}
int bcm4313_connect(const struct KernelApi* api,const struct WifiConnectRequest* request,struct WifiConnectionStatus* link,usize size) {
    if(!api || !api->mem_alloc || !api->mem_free || !request || !link || size<sizeof(*link))return -1;
    zero(link,sizeof(*link));link->size=sizeof(*link);
    if(busy){link->error=-2;return -2;}
    struct WifiScanResult* result=api->mem_alloc(sizeof(*result));if(!result)return -3;
    int rc=radio_run(api,result,sizeof(*result),request,link,0);if(rc)api->mem_free(result);return rc;
}
int bcm4313_status(struct WifiConnectionStatus* out,usize size) {
    if(!out||size<sizeof(*out))return -1;
    if(connected){if(!connected->tx_stopping&&map(connected,D11))tx_service(connected);*out=connected->link;}
    else{zero(out,sizeof(*out));out->size=sizeof(*out);}return 0;
}
int bcm4313_disconnect(void) {
    struct ScanContext* c=connected;if(!c)return busy?-19:0;
    c->link.connected=0;c->tx_stopping=1;wifi_lcn_stop();
    if(map(c,D11)){wr(c,0x12c,0);wr(c,0x24,0);wr(c,0x120,0x84000404);wr(c,0x200,0);wr(c,RX_REG,0);}
    drv_pci_write16(&c->pci,4,(c->command|0x402U)&~4U);
    int off=!(drv_pci_read(&c->pci,4)&4U);
    if(!map(c,WRAPPER))off=0;
    else {wr(c,0x800,1);delay(c,10);wr(c,0x408,c->old_ioctl);delay(c,10);off=off&&read32(c,0x800)==1&&read32(c,0x408)==c->old_ioctl;}
    if(!off){connection_message(c,"DMA shutdown failed; driver pinned until reboot",-19);return -19;}
    if(map(c,CC)) {
        for(u32 i=0;i<3;i++)cc_index_write(c,0x660,i+2,c->saved_pll[i]);
        wr(c,0x600,c->saved_pmu|0x400);cc_index_write(c,0x658,0,c->saved_reg);cc_index_write(c,0x650,0,c->saved_chip);
        wr(c,0x618,c->saved_min);wr(c,0x61c,c->saved_max);wr(c,0x650,c->saved_index[0]);wr(c,0x658,c->saved_index[1]);wr(c,0x660,c->saved_index[2]);
    }
    drv_pci_write(&c->pci,0x80,c->saved_window);
    if(c->msi)drv_pci_write16(&c->pci,c->msi+2,c->msi_ctl);
    if(c->msix)drv_pci_write16(&c->pci,c->msix+2,c->msix_ctl);
    drv_pci_write16(&c->pci,4,c->command);
    const struct KernelApi* api=c->api;api->mem_free(c->dma_memory);api->mem_free(c->tx_memory);api->mem_free(c->result);
    release_hotspot(c);
    wifi_wipe(c,sizeof(*c));api->mem_free(c);connected=0;busy=0;return 0;
}
int ethernet_init(u8 mac[6]) {if(!connected||connected->ap||!connected->link.connected)return 0;for(u32 i=0;i<6;i++)mac[i]=connected->link.mac[i];return 1;}
int ethernet_link(void){return connected&&!connected->ap&&connected->link.connected;}
int ethernet_send(const u8* data,usize size) {
    struct ScanContext* c=connected;if(!c||c->ap||!c->link.connected||size<14||size>1514)return 0;
    u8 frame[1600];usize h=data_header(c,frame,data,(u16)(((u16)data[12]<<8)|data[13]),c->link.ht20);
    for(usize i=14;i<size;i++)frame[h+i-14]=data[i];
    usize n=size+h-14;
    if(c->secure && wifi_ccmp_encrypt(c->wpa.ptk+32,frame,&n,sizeof(frame),++c->wpa.tx_pn))return 0;
    int rc=transmit_packet(c,frame,n,1);
    if(rc==2)return 0;
    if(rc){if(!c->tx_error)tx_fail(c,"Transmit error; reconnect required",-54);return 0;}
    c->link.tx_bytes+=size;return 1;
}
int ethernet_receive(u8* out,usize cap) {
    struct ScanContext* c=connected;if(!c||c->ap||!c->link.connected)return 0;
    if(map(c,D11) && tx_service(c))return 0;
    if(c->amsdu_bytes) {
        int bytes=wifi_amsdu_next(c->station_frame,c->amsdu_bytes,&c->amsdu_offset,out,cap);
        if(bytes>0){c->link.rx_bytes+=(u32)bytes;return bytes;}
        c->amsdu_bytes=c->amsdu_offset=0;
    }
    for(u32 i=0;i<32;i++) {
        u8* frame=c->station_frame;usize n=0;
        int rc=station_receive(c,frame,&n);if(rc<0){c->link.connected=0;return 0;}
        if(!rc){if(!n)return 0;continue;}
        if((frame[0]&0x80) && (frame[24]&0x80)) {
            c->amsdu_bytes=n;c->amsdu_offset=0;
            int bytes=wifi_amsdu_next(frame,n,&c->amsdu_offset,out,cap);
            if(bytes>0){c->link.rx_bytes+=(u32)bytes;return bytes;}
            c->amsdu_bytes=c->amsdu_offset=0;continue;
        }
        usize written=0;if(!wifi_rx_ethernet(frame,n,out,cap,&written)){c->link.rx_bytes+=written;return (int)written;}
    }
    return 0;
}
void ethernet_debug(struct NetDebugInfo* out) {
    const char* name="BCM4313";for(u32 i=0;i<8;i++)out->driver[i]=name[i];
    if(connected){out->available=connected->link.connected;out->rx_errors=connected->result->rejected;}
}
