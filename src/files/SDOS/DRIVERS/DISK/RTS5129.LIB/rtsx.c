/* SPDX-License-Identifier: GPL-2.0-only */
/* SDOS native RTS5129 SD driver. Protocol/register sequencing derived from
 * Linux v6.12 rtsx_usb.c and rtsx_usb_sdmmc.c:
 * Copyright(c) 2009-2013 Realtek Semiconductor Corp. All rights reserved.
 * Author: Roger Tseng <rogerable@realtek.com>
 * SDOS adaptation: bounded PIO/DMA, SD initialization, loadable disk ABI.
 */
#include "rtsx.h"
#include "rtsx_regs.h"

#define RTS_READERS 4U
#define RTS_LOCATION_BASE 0x10000U
#define RTS_CMD_BYTES 1024U
#define RTS_IO -1
#define RTS_TIMEOUT -2
#define RTS_CARD -3
#define RTS_ABSENT -4
#define RTS_UNSUPPORTED -5
#define RTS_PROTECTED -6
#define RTS_BUSY -7
#define RTS_CHANGED -8

struct Reader {
    struct UsbDeviceInfo usb;
    u32 used, initialized, ready, high_capacity, read_only, csd_read_only;
    u32 ever_ready, faulted, needs_clear;
    u32 epoch, wp_reasons;
    u32 rca, package, last_error;
    u32 response_requested, response_required;
    int response_actual;
    u32 stage, command, init_stage, init_command;
    int init_error;
    u32 init_response_requested, init_response_required;
    int init_response_actual;
    unsigned long long sectors;
    u8 cid[16], csd[16];
    u8 packet[RTS_CMD_BYTES] __attribute__((aligned(16)));
    u8 response[32] __attribute__((aligned(16)));
    u8 sector[512] __attribute__((aligned(16)));
    u8 dma[1024] __attribute__((aligned(16)));
    u32 commands;
};
static const struct UsbDeviceHost* usb_host;
static struct Reader readers[RTS_READERS];
/* Never spin with a preempted owner: return failure rather than interleave
 * register sequences, including rescan versus a sector write. */
static volatile u32 busy;
static int lock(void) { return !__sync_lock_test_and_set(&busy, 1); }
static void unlock(void) { __sync_lock_release(&busy); }
static void zero(void* p, u32 n) { u8* b=p; while(n--) *b++=0; }
static void copy(void* d, const void* s, u32 n) {
    u8* a=d; const u8* b=s; while(n--) *a++=*b++;
}
static u32 be32(const u8* p) {
    return ((u32)p[0]<<24)|((u32)p[1]<<16)|((u32)p[2]<<8)|p[3];
}
static int present(struct Reader* r) {
    return usb_host->present(r->usb.handle)>0;
}
static int completed(struct Reader* r, int actual, u32 expected) {
    if(actual==(int)expected) return 0;
    /* A nonnegative short completion has released host DMA, but the reader's
     * command/data stream needs clearing. Negative or impossible results do
     * not establish ownership: pin all buffers until host recovery is safe. */
    if(actual<0||(u32)actual>expected) r->faulted=1;
    r->needs_clear=1;
    return RTS_IO;
}
/* EP0 register opcode lives in wValue bits 15:14 over a 14-bit address. All
 * register addresses here are 0xFCxx-0xFFxx, so the address must be masked
 * before ORing the opcode in; otherwise every request decodes as a write. */
static int reg_write(struct Reader* r, u16 address, u8 mask, u8 value) {
    if(r->faulted) return RTS_IO;
    u16 a=(u16)((address&0x3fffU)|0xc000U);
    int n=usb_host->control(r->usb.handle,0x40,0,
                           (u16)((a<<8)|(a>>8)),(u16)(mask|((u16)value<<8)),0,0);
    return completed(r,n,0);
}
static int bulk(struct Reader* r, u8 endpoint, void* data, u32 bytes) {
    if(r->faulted) return RTS_IO;
    return completed(r,usb_host->bulk(r->usb.handle,endpoint,data,bytes),bytes);
}
static int receive_response(struct Reader* r,u32 required);
static int send(struct Reader* r, u32 response_bytes);
static void batch(struct Reader* r);
static int add(struct Reader* r, u8 type, u16 address, u8 mask, u8 value);
static int reg_read(struct Reader* r, u16 address, u8* value) {
    /* Linux rtsx_usb_read_register: one READ_REG command in a bulk packet
     * (MODE_CR), result from bulk IN. The G510's RTS5129 returns no data
     * for EP0 register reads (verified over remote debugging). */
    if(r->faulted) return RTS_IO;
    batch(r);
    (void)add(r,0,address,0,0);
    int e=send(r,1);
    if(e) return e;
    *value=r->response[0];
    return 0;
}
static int receive_response(struct Reader* r,u32 required) {
    if(r->faulted||!required||required>sizeof(r->response))return RTS_IO;
    u32 requested=(required+3)&~3U;
    zero(r->response,sizeof(r->response));
    int actual=usb_host->bulk(r->usb.handle,r->usb.bulk_in,r->response,requested);
    r->response_requested=requested;r->response_required=required;r->response_actual=actual;
    /* USB responses are requested in four-byte units, but trailing padding
     * is not payload. Command OUT, PIO and DMA data still use exact bulk(). */
    if(actual>=(int)required&&actual<=(int)requested)return 0;
    return completed(r,actual,requested);
}
static void batch(struct Reader* r) {
    zero(r->packet,12);
    r->packet[0]='R'; r->packet[1]='T'; r->packet[2]='C'; r->packet[3]='R';
    r->commands=0;
}
static int add(struct Reader* r, u8 type, u16 address, u8 mask, u8 value) {
    if(r->commands>=(RTS_CMD_BYTES-8)/4) return RTS_IO;
    u8* p=r->packet+8+4*r->commands++;
    p[0]=(u8)((type<<6)|((address>>8)&0x3f)); p[1]=(u8)address;
    p[2]=mask; p[3]=value;
    return 0;
}
static void wr(struct Reader* r, u16 address, u8 mask, u8 value) {
    /* All static batches below contain fewer than 32 commands. */
    (void)add(r,1,address,mask,value);
}
static int send(struct Reader* r, u32 response_bytes) {
    if(response_bytes>sizeof(r->response)) return RTS_IO;
    r->packet[5]=(u8)(r->commands>>8); r->packet[6]=(u8)r->commands;
    r->packet[7]=response_bytes?1:0;
    int e=bulk(r,r->usb.bulk_out,r->packet,8+4*r->commands);
    if(!e && response_bytes)e=receive_response(r,response_bytes);
    return e;
}
static int clear_error(struct Reader* r) {
    /* Reader-local FIFO/FSM recovery only, never a USB/HBA reset. */
    if(reg_write(r,CARD_STOP,0x44,0x44)||reg_write(r,MC_FIFO_CTL,1,1)||
       reg_write(r,MC_DMA_RST,1,1)||reg_write(r,SFSM_ED,0xf8,0xf8)) return RTS_IO;
    r->needs_clear=0;
    return 0;
}
static int wait_transfer(struct Reader* r, u8 required, u32 timeout) {
    for(u32 elapsed=0;elapsed<timeout;elapsed++) {
        u8 v;
        if(!present(r)) return RTS_ABSENT;
        int e=reg_read(r,SD_TRANSFER,&v);
        if(e) return e;
        if(v&SD_TRANSFER_ERR) return RTS_CARD;
        if((v&required)==required) return 0;
        usb_host->delay_ms(1);
    }
    return RTS_TIMEOUT;
}
static void response_fields(struct Reader* r,u16 base,u32 count) {
    for(u32 i=0;i<count;i++) (void)add(r,0,base+i,0,0);
    (void)add(r,0,SD_STAT1,0,0);
}
static int start_transfer(struct Reader* r,u8 required,u32 timeout,u16 base,u32 count) {
    /* Status precedes the response registers in the same packet. Only use
     * that response if this fresh status proves completion; an early snapshot
     * is discarded and fetched again after the full bounded EP0 wait. */
    (void)add(r,0,SD_TRANSFER,0,0);
    response_fields(r,base,count);
    int e=send(r,count+2);
    if(e) return e;
    if(r->response[0]&SD_TRANSFER_ERR) return RTS_CARD;
    if((r->response[0]&required)==required) {
        copy(r->response,r->response+1,count+1);
        return 0;
    }
    e=wait_transfer(r,required,timeout);
    if(e)return e;
    batch(r);response_fields(r,base,count);
    return send(r,count+1);
}
static int card_status(struct Reader* r,u8* status,u8* events) {
    if(!present(r)) return RTS_ABSENT;
    /* Fresh every time, not a timed cache. Linux also batches CARD_EXIST and
     * OCPSTAT; include the SD change latch in the same ordered snapshot. */
    batch(r);
    (void)add(r,0,CARD_EXIST,0,0);(void)add(r,0,OCPSTAT,0,0);
    (void)add(r,0,CARD_INT_PEND,0,0);
    if(send(r,3))return RTS_IO;
    *status=(r->response[0]>>2)&15;*events=r->response[2];
    /* Never power a card after over-current, or share SD pins with MS/xD. */
    if((r->response[1]&3)||(*status&MS_XD_CD)) return RTS_UNSUPPORTED;
    return 0;
}
static int phy_write(struct Reader* r, u8 address, u8 value) {
    batch(r);
    wr(r,HS_VSTAIN,255,value); wr(r,HS_VCONTROL,255,address&15);
    wr(r,HS_VLOADM,255,0); wr(r,HS_VLOADM,255,0); wr(r,HS_VLOADM,255,1);
    wr(r,HS_VCONTROL,255,address>>4);
    wr(r,HS_VLOADM,255,0); wr(r,HS_VLOADM,255,0); wr(r,HS_VLOADM,255,1);
    return send(r,0);
}
static int chip_init(struct Reader* r) {
    u8 version,package,mode;
    if(reg_write(r,SFSM_ED,0xf8,0xf8)||reg_write(r,FPDCTL,1,0)) return RTS_IO;
    usb_host->delay_ms(1);
    if(reg_write(r,CLK_DIV,0x80,0)||reg_read(r,HW_VERSION,&version)||
       reg_read(r,CARD_SHARE_MODE,&package)) return RTS_IO;
    r->package=(package&4)?1:0;
    batch(r);
    if(r->package) {
        wr(r,CARD_PWR_CTL,0x0c,0x08); wr(r,CARD_PWR_CTL,0x60,0x60);
        wr(r,CARD_PULL_CTL1,0x30,0x10); wr(r,CARD_PULL_CTL1+4,3,1);
        wr(r,CARD_PULL_CTL1+5,0x0c,4);
    }
    wr(r,SYS_DUMMY0,1,1); wr(r,CD_DEGLITCH_WIDTH,255,8);
    wr(r,CD_DEGLITCH_EN,4,0); wr(r,SD30_DRIVE_SEL,7,1);
    wr(r,CARD_DRIVE_SEL,3,0); wr(r,LDO_POWER_CFG,0xe0,0);
    wr(r,CARD_DMA1_CTL,2,2); wr(r,CARD_INT_PEND,0x1c,0x1c);
    if(send(r,0)||reg_read(r,CFG_MODE,&mode)) return RTS_IO;
    if(((mode&0x80)||(mode&3)==1)&&phy_write(r,0xc2,0x7c)) return RTS_IO;
    r->initialized=1;
    return 0;
}
static int power(struct Reader* r, int on) {
    static const u8 pulls[2][2][6]={
        {{0x65,0x55,0x95,0x55,0x56,0x59},{0xa5,0x9a,0xa5,0x9a,0x65,0x5a}},
        {{0x55,0x55,0x95,0x55,0x55,0xa5},{0xaa,0xaa,0xa9,0x55,0x55,0xa5}}
    };
    batch(r);
    if(on) {
        wr(r,CARD_SELECT,7,2); wr(r,CARD_SHARE_MODE,3,1); wr(r,CARD_CLK_EN,4,4);
    } else {
        wr(r,CARD_CLK_EN,4,0); wr(r,CARD_OE,4,0);
        wr(r,CARD_PWR_CTL,3,3); wr(r,CARD_PWR_CTL,15,11);
    }
    for(u32 i=0;i<6;i++) wr(r,CARD_PULL_CTL1+i,255,pulls[r->package][on!=0][i]);
    if(send(r,0)) return RTS_IO;
    if(!on) return 0;
    if(reg_write(r,CARD_PWR_CTL,3,2)) return RTS_IO;
    usb_host->delay_ms(1);
    batch(r); wr(r,CARD_PWR_CTL,15,0); wr(r,CARD_OE,4,4);
    return send(r,0);
}
static int clock_set(struct Reader* r, int initial) {
    /* Linux's SD default-speed timing: initial ~234 kHz, then 25 MHz.
     * Internal SSC is doubled for normal SD20 operation; no UHS/1.8V. */
    u32 mhz=initial?30:50, n=mhz-2, div=0, depth=2;
    while(n<60&&div<2) { n=(n+2)*2-2; div++; }
    if(div>0) depth=depth>div-1?depth-(div-1):1;
    batch(r);
    wr(r,SD_CFG1,0xcf,initial?0x80:0);
    wr(r,CARD_CLK_SOURCE,255,0x24);
    wr(r,SD_PUSH_POINT_CTL,255,0); wr(r,SD_SAMPLE_POINT_CTL,8,0);
    wr(r,CLK_DIV,0x80,0x80); wr(r,CLK_DIV,0x3f,(u8)((div<<4)|(60/mhz+3)));
    wr(r,SSC_CTL1,0x80,0); wr(r,SSC_CTL2,3,(u8)depth);
    wr(r,SSC_DIV_N_0,255,(u8)n); wr(r,SSC_CTL1,0x80,0x80);
    if(send(r,0)||reg_write(r,SSC_CTL1,255,0xd0)) return RTS_IO;
    usb_host->delay_ms(1);
    return reg_write(r,CLK_DIV,0x80,0);
}
static void command_fields(struct Reader* r, u8 command, u32 arg) {
    wr(r,SD_CMD0,255,0x40|command);
    for(u32 i=0;i<4;i++) wr(r,SD_CMD1+i,255,(u8)(arg>>(24-8*i)));
}
static int command(struct Reader* r, u8 cmd, u32 arg, u8 type, u32* response, u8* long_response) {
    r->stage=RTSX_STAGE_COMMAND;r->command=cmd;
    u32 count=type==SD_RSP_R2?16:(type==SD_RSP_R0?0:5);
    batch(r); command_fields(r,cmd,arg); wr(r,SD_CFG2,255,type);
    wr(r,CARD_DATA_SOURCE,1,1); wr(r,SD_TRANSFER,255,SD_TRANSFER_START|SD_TM_CMD_RSP);
    int e=start_transfer(r,SD_TRANSFER_END|SD_STAT_IDLE,type==SD_RSP_R1B?3000:200,
        type==SD_RSP_R2?PPBUF_BASE2:SD_CMD0,count);
    if(e) { if(!r->faulted&&clear_error(r)) e=RTS_IO; return e; }
    if(type==SD_RSP_R0) return 0;
    if((r->response[0]&0xc0)||(!(type&SD_NO_CHECK_CRC7)&&(r->response[count]&SD_CRC7_ERR)))
        return RTS_CARD;
    if(type==SD_RSP_R2) {
        /* Controller omits the R2 CRC/end byte. Strip wire header, retain
         * 120 payload bits, and supply dummy CRC/end as Linux does. */
        if(long_response) { copy(long_response,r->response+1,15); long_response[15]=1; }
    } else if(response) *response=be32(r->response+1);
    return 0;
}
static int r1_except(struct Reader* r, u8 cmd, u32 arg, u8 type, u32* out, u32 ignored) {
    u32 response=0;
    int e=command(r,cmd,arg,type,&response,0);
    if(e) return e;
    if(out) *out=response;
    return (response&R1_ERRORS&~ignored)?RTS_CARD:0;
}
static int r1(struct Reader* r, u8 cmd, u32 arg, u8 type, u32* out) {
    return r1_except(r,cmd,arg,type,out,0);
}
static u32 csd_bits(const u8* csd, u32 low, u32 bits) {
    u32 value=0;
    for(u32 i=0;i<bits;i++) {
        u32 b=low+i;
        value|=((u32)(csd[15-b/8]>>(b%8))&1U)<<i;
    }
    return value;
}
static int capacity(struct Reader* r) {
    u32 structure=csd_bits(r->csd,126,2);
    u32 classes=csd_bits(r->csd,84,12);
    if(!(classes&4)) return RTS_UNSUPPORTED;
    if(structure==1&&r->high_capacity) {
        r->sectors=((unsigned long long)csd_bits(r->csd,48,22)+1)<<10;
    } else if(structure==0&&!r->high_capacity) {
        u32 length=csd_bits(r->csd,80,4), mult=csd_bits(r->csd,47,3);
        if(length<9||length>11) return RTS_UNSUPPORTED;
        r->sectors=((unsigned long long)csd_bits(r->csd,62,12)+1)<<(mult+2+length-9);
        if(r->sectors>0x800000ULL) return RTS_UNSUPPORTED;
    } else return RTS_UNSUPPORTED;
    if(!r->sectors||r->sectors>0x100000000ULL) return RTS_UNSUPPORTED;
    r->csd_read_only=!(classes&16)||csd_bits(r->csd,12,2);
    r->wp_reasons=(r->wp_reasons&RTSX_INFO_LOCK_SWITCH)|
        (!(classes&16)?RTSX_INFO_NO_WRITE_CLASS:0)|
        (csd_bits(r->csd,13,1)?RTSX_INFO_CSD_PERMANENT:0)|
        (csd_bits(r->csd,12,1)?RTSX_INFO_CSD_TEMPORARY:0);
    r->read_only|=r->csd_read_only;
    return 0;
}
static int ready_status(struct Reader* r) {
    for(u32 i=0;i<300;i++) {
        u32 status;
        int e=r1(r,13,r->rca,SD_RSP_R1,&status);
        if(e) return e;
        if((status&0x1f00)==0x900) return 0; /* READY_FOR_DATA and TRAN. */
        u32 state=(status>>9)&15;
        if(state!=6&&state!=7) return RTS_CARD; /* Only RCV/PRG may be busy. */
        usb_host->delay_ms(10);
    }
    return RTS_TIMEOUT;
}
static int sd_init(struct Reader* r) {
    r->stage=RTSX_STAGE_POWER;
    u32 response=0,ocr=0;
    int e;
    if(power(r,0)) return RTS_IO;
    usb_host->delay_ms(20);
    if(reg_write(r,LDO_POWER_CFG,0x1c,0x1c)||reg_write(r,SD_PAD_CTL,0x80,0)||
       power(r,1)||clock_set(r,1)) return RTS_IO;
    if(reg_write(r,SD_BUS_STAT,0xc0,0x80)) return RTS_IO;
    usb_host->delay_ms(10); /* At least 74 initial clock cycles after power-up. */
    if(reg_write(r,SD_BUS_STAT,0xc0,0)) return RTS_IO;
    e=command(r,0,0,SD_RSP_R0,0,0);
    if(e) return e;
    e=command(r,8,0x1aa,SD_RSP_R1,&response,0);
    int v2=!e&&response==0x1aa;
    if(e&&e!=RTS_TIMEOUT&&e!=RTS_CARD) return e;
    if(!e&&!v2&&!(response&(1U<<22))) return RTS_UNSUPPORTED;
    for(u32 i=0;i<100;i++) {
        e=r1(r,55,0,SD_RSP_R1,&response);
        if(e) return e;
        if(!(response&0x20)) return RTS_UNSUPPORTED;
        e=command(r,41,0x00300000U|(v2?0x40000000U:0),SD_RSP_R3,&ocr,0);
        if(e) return e;
        if(ocr&0x80000000U) break;
        usb_host->delay_ms(10);
    }
    if(!(ocr&0x80000000U)) return RTS_TIMEOUT;
    if(!(ocr&0x00300000U)) return RTS_UNSUPPORTED;
    r->high_capacity=(ocr>>30)&1;
    if(r->high_capacity&&!v2) return RTS_UNSUPPORTED;
    e=command(r,2,0,SD_RSP_R2,0,r->cid); if(e) return e;
    e=command(r,3,0,SD_RSP_R1,&response,0); if(e) return e;
    r->rca=response&0xffff0000U;
    if(!r->rca||(response&0xe000)) return RTS_CARD;
    e=command(r,9,r->rca,SD_RSP_R2,0,r->csd); if(e) return e;
    r->stage=RTSX_STAGE_CAPACITY;
    e=capacity(r); if(e) return e;
    e=r1(r,7,r->rca,SD_RSP_R1B,0); if(e) return e;
    if(!r->high_capacity) { e=r1(r,16,512,SD_RSP_R1,0); if(e) return e; }
    r->stage=RTSX_STAGE_CLOCK;
    if(clock_set(r,0)) return RTS_IO;
    return ready_status(r);
}
static void media_info(struct Reader* r, struct DiskMedia* media) {
    zero(media,sizeof(*media));
    media->disk_class=STORAGE_REMOVABLE; media->medium=STORAGE_MEDIUM_SD;
    media->native_sector_bytes=512;
    media->flags=r->ready?STORAGE_CAPACITY_KNOWN:STORAGE_NO_MEDIA;
    if(r->read_only) media->flags|=STORAGE_READ_ONLY;
    media->sectors=r->ready?r->sectors:0;
}
static void offline(struct Reader* r,int error) {
    if(r->ready){if(!++r->epoch)r->epoch=1;}
    r->ready=0;r->sectors=0;r->last_error=(u32)error;
    r->needs_clear=1;
    if(error==RTS_IO) r->initialized=0;
    /* completed() quarantines ambiguous host transfers immediately, before
     * any cleanup can reuse a buffer. Presence alone cannot clear that latch. */
    if(!present(r))r->faulted=1;
}
static void protection_status(struct Reader* r,u8 status) {
    r->wp_reasons=(r->wp_reasons&~RTSX_INFO_LOCK_SWITCH)|((status&SD_WP)?RTSX_INFO_LOCK_SWITCH:0);
    r->read_only=r->csd_read_only||((status&SD_WP)!=0);
}
static int check_card(struct Reader* r) {
    u8 status=0;
    if(r->faulted) return RTS_ABSENT;
    u8 events=0;
    int e=card_status(r,&status,&events);
    if(e){offline(r,e);return e;}
    int changed=0;
    if(r->ready&&(!(status&SD_CD)||(events&4))){
        changed=(status&SD_CD)?RTS_CHANGED:RTS_ABSENT;
        offline(r,changed);
    }
    if(events&4){
        e=reg_write(r,CARD_INT_PEND,4,4);
        if(e){offline(r,e);return e;}
    }
    protection_status(r,status);
    return (status&SD_CD)?changed:RTS_ABSENT;
}
static int verify_identity(struct Reader* r) {
    /* CMD10 is a standby-state command. Verify the full CID payload before
     * writes even if a remove/reinsert wasn't observed by our polling. */
    u8 cid[16];
    int e=command(r,7,0,SD_RSP_R0,0,0);
    if(!e)e=command(r,10,r->rca,SD_RSP_R2,0,cid);
    if(!e)for(u32 i=0;i<15;i++)if(cid[i]!=r->cid[i]){e=RTS_CHANGED;break;}
    if(!e)e=r1(r,7,r->rca,SD_RSP_R1B,0);
    if(e)offline(r,e);
    return e;
}
static int settle_card(struct Reader* r,int first) {
    /* Explicit activation only. Two live present samples 10 ms apart, with
     * at most 100 ms to settle; never hide removal during ordinary I/O. */
    u32 stable=first==0;int e=first;
    for(u32 elapsed=0;elapsed<100;elapsed+=10) {
        usb_host->delay_ms(10);
        e=check_card(r);
        if(r->faulted)return e;
        if(!e){if(++stable==2)return 0;}
        else if(e==RTS_ABSENT||e==RTS_CHANGED)stable=0;
        else return e;
    }
    return e?e:RTS_TIMEOUT;
}
static int probe_once(struct Reader* r,int rescan) {
    if(r->faulted)return RTS_ABSENT;
    int e=0;
    if(r->needs_clear) {
        if(!rescan)return RTS_ABSENT;
        r->stage=RTSX_STAGE_CLEAR;
        e=clear_error(r);
        if(e){offline(r,e);return e;}
    }
    if(!r->initialized){
        if(!rescan)return RTS_ABSENT;
        r->stage=RTSX_STAGE_CHIP;
        e=chip_init(r);
        if(e){offline(r,e);return e;}
    }
    r->stage=RTSX_STAGE_DETECT;
    e=check_card(r);
    if(rescan&&!r->ready&&!r->faulted&&(e==0||e==RTS_ABSENT||e==RTS_CHANGED)) {
        r->stage=RTSX_STAGE_SETTLE;
        e=settle_card(r,e);
    }
    if(e)return e;
    if(r->ready&&rescan)e=verify_identity(r);
    /* A short transport failure offlines and invalidates chip initialization.
     * The rescan retry must restart the full preparation path above. */
    if(e==RTS_IO)return e;
    if(r->faulted)return RTS_ABSENT;
    if(r->ready||!rescan)return e;
    r->ready=0; r->sectors=0; r->read_only=0; r->csd_read_only=0;
    if(!r->faulted) {
        r->read_only=(r->wp_reasons&RTSX_INFO_LOCK_SWITCH)!=0;
        e=sd_init(r);
        if(!e){
            r->stage=RTSX_STAGE_VERIFY;
            u8 status=0,events=0;
            e=card_status(r,&status,&events);
            if(!e&&!(status&SD_CD))e=RTS_ABSENT;
            if(!e&&(events&4))e=RTS_CHANGED;
            if(!e){
                protection_status(r,status);
                if(!++r->epoch)r->epoch=1;
                r->ready=r->ever_ready=1;
            }
        }
        if(e){
            offline(r,e);
            if(!r->faulted&&(clear_error(r)||power(r,0))) {e=RTS_IO;offline(r,e);}
        }
    }
    r->last_error=(u32)e;
    return e;
}
static int probe(struct Reader* r,int rescan) {
    if(r->faulted)return RTS_ABSENT; /* Preserve the original transport error. */
    int e=probe_once(r,rescan);
    /* Initialization commands do not write media. One explicit-rescan retry
     * is safe only while USB completion is known and media remains offline.
     * Normal read/write callbacks never enter this retry path. */
    if(rescan&&!r->ready&&!r->faulted&&
       (e==RTS_IO||e==RTS_TIMEOUT||e==RTS_CARD||e==RTS_CHANGED))
        e=probe_once(r,1);
    r->last_error=(u32)e;
    if(rescan) {
        r->init_stage=e?r->stage:RTSX_STAGE_READY;r->init_command=r->command;
        r->init_error=e;r->init_response_requested=r->response_requested;
        r->init_response_required=r->response_required;r->init_response_actual=r->response_actual;
    }
    return e;
}
static int ppbuf(struct Reader* r, int write) {
    batch(r);
    r->packet[4]=write?2:1; r->packet[5]=2; r->packet[6]=0;
    r->packet[7]=write?0:1; r->packet[8]=PPBUF_BASE2>>8;
    r->packet[9]=(u8)PPBUF_BASE2;
    if(write) copy(r->packet+12,r->sector,512);
    int e=bulk(r,r->usb.bulk_out,r->packet,write?524:12);
    if(!e&&!write) e=bulk(r,r->usb.bulk_in,r->sector,512);
    return e;
}
static int sector_transfer(struct Reader* r, u32 lba, int write) {
    int e;
    if(r->faulted||!r->ready||(unsigned long long)lba>=r->sectors) return RTS_ABSENT;
    e=check_card(r); if(e) return e;
    if(!r->ready)return RTS_CHANGED;
    if(write&&r->read_only) return RTS_PROTECTED;
    if(write){
        e=verify_identity(r);if(e)return e;
        e=check_card(r);if(e)return e;
        if(!r->ready)return RTS_CHANGED;
        if(r->read_only)return RTS_PROTECTED;
    }
    if(write) { e=ppbuf(r,1); if(e) return e; }
    batch(r);
    command_fields(r,write?24:17,r->high_capacity?lba:lba*512U);
    wr(r,SD_BYTE_CNT_L,255,0); wr(r,SD_BYTE_CNT_H,255,2);
    wr(r,SD_BLOCK_CNT_L,255,1); wr(r,SD_BLOCK_CNT_H,255,0);
    wr(r,SD_CFG2,255,SD_RSP_R1); wr(r,CARD_DATA_SOURCE,1,1);
    wr(r,SD_TRANSFER,255,SD_TRANSFER_START|(write?SD_TM_AUTO_WRITE_2:SD_TM_NORMAL_READ));
    e=start_transfer(r,SD_TRANSFER_END,write?3000:1000,SD_CMD1,4);
    if(e) return e;
    if((be32(r->response)&R1_ERRORS)||(r->response[4]&(SD_DATA_ERRORS|SD_CRC7_ERR))) return RTS_CARD;
    if(write) return ready_status(r);
    return ppbuf(r,0);
}
static int multi_transfer(struct Reader* r, u32 lba, u32 count, void* data, int write) {
    int e=check_card(r);
    if(e) return e;
    if(!r->ready) return RTS_CHANGED;
    if(write) {
        if(r->read_only) return RTS_PROTECTED;
        e=verify_identity(r);
        if(!e) e=check_card(r);
        if(e) return e;
        if(!r->ready) return RTS_CHANGED;
        if(r->read_only) return RTS_PROTECTED;
    }
    e=r1(r,write?25:18,r->high_capacity?lba:lba*512U,SD_RSP_R1,0);
    if(e) return e;
    u32 bytes=count*512U;
    batch(r);
    wr(r,SD_BYTE_CNT_L,255,0); wr(r,SD_BYTE_CNT_H,255,2);
    wr(r,SD_BLOCK_CNT_L,255,(u8)count); wr(r,SD_BLOCK_CNT_H,255,(u8)(count>>8));
    wr(r,CARD_DATA_SOURCE,1,0); /* Ring buffer, not the 512-byte ping-pong buffer. */
    for(u32 i=0;i<4;i++) wr(r,MC_DMA_TC0+i,255,(u8)(bytes>>(8*i)));
    wr(r,MC_DMA_CTL,15,write?9:11); /* DMA enable, 512-byte packets, direction. */
    wr(r,SD_CFG2,255,write?0x84:0);
    wr(r,SD_TRANSFER,255,SD_TRANSFER_START|(write?SD_TM_AUTO_WRITE_3:SD_TM_AUTO_READ_3));
    (void)add(r,2,SD_TRANSFER,SD_TRANSFER_END,SD_TRANSFER_END);
    /* CHECK must be the last command: with a data stage the reader answers
     * only that one byte (as Linux expects). A READ queued behind it made
     * the G510's reader never send the response at all. */
    r->packet[5]=(u8)(r->commands>>8); r->packet[6]=(u8)r->commands;
    r->packet[7]=write?5:3; /* Command, data OUT/IN, then response. */
    e=bulk(r,r->usb.bulk_out,r->packet,8+4*r->commands);
    /* The bootstrap USB host accepts at most 1024 bytes per transaction.
     * Keep that ABI limit while the reader streams one multi-block request. */
    for(u32 offset=0;!e&&offset<bytes;offset+=1024) {
        u32 n=bytes-offset; if(n>1024)n=1024;
        /* Never give the host caller-owned memory that may outlive a failed
         * callback. The pinned bounce buffer is not reused after ambiguity. */
        if(write) copy(r->dma,(u8*)data+offset,n);
        e=bulk(r,write?r->usb.bulk_out:r->usb.bulk_in,r->dma,n);
        if(!e&&!write) copy((u8*)data+offset,r->dma,n);
    }
    if(!e) e=receive_response(r,1);
    if(!e&&((r->response[0]&SD_TRANSFER_ERR)||!(r->response[0]&SD_TRANSFER_END))) e=RTS_CARD;
    u8 data_status=0;
    if(!e) e=reg_read(r,SD_STAT1,&data_status);
    if(!e&&(data_status&(SD_DATA_ERRORS|SD_CRC7_ERR))) e=RTS_CARD;
    /* Never retry an ambiguous write. The caller offlines failed media and
     * clears the reader FSM; only completed DMA requests get a normal stop. */
    /* A card reads ahead until it is told to stop. After its last sector it may
     * therefore report OUT_OF_RANGE although all data is right; the SD
     * specification says to ignore that here. The data was checked above. */
    int at_end=!write&&(unsigned long long)lba+count==r->sectors;
    if(!e) e=r1_except(r,12,0,SD_RSP_R1B,0,at_end?R1_OUT_OF_RANGE:0);
    if(!e) e=reg_write(r,MC_FIFO_CTL,1,1);
    if(!e&&write) e=ready_status(r);
    if(!e) e=check_card(r);
    if(!e&&!r->ready) e=RTS_CHANGED;
    return e;
}
static int transfer(void* context, u32 lba, u32 count, void* data, int write) {
    struct Reader* r=context;
    if(!r||!data||!count||count>DISK_BATCH_SECTORS||!usb_host||!lock()) return 0;
    if(!r->used||!r->ready||(unsigned long long)lba+count>r->sectors||
       (unsigned long long)lba+count>0x100000000ULL||
       (!r->high_capacity&&(unsigned long long)lba+count>0x800000ULL)) { unlock(); return 0; }
    int e=0;
    if(count>1) e=multi_transfer(r,lba,count,data,write);
    else {
        if(write) copy(r->sector,data,512);
        e=sector_transfer(r,lba,write);
        if(!e&&!write) copy(data,r->sector,512);
    }
    if(e&&e!=RTS_PROTECTED) {
        offline(r,e);
        if(!r->faulted&&clear_error(r)) {e=RTS_IO;offline(r,e);}
    }
    r->last_error=(u32)e;
    unlock();
    return !e;
}
static int read_one(void* r,u32 lba,void* out) { return transfer(r,lba,1,out,0); }
static int write_one(void* r,u32 lba,const void* in) { return transfer(r,lba,1,(void*)in,1); }
static int read_many(void* r,u32 lba,u32 n,void* out) { return transfer(r,lba,n,out,0); }
static int write_many(void* r,u32 lba,u32 n,const void* in) { return transfer(r,lba,n,(void*)in,1); }
static void fill_ops(struct Reader* r,struct DiskOps* ops) {
    ops->read=read_one; ops->write=write_one; ops->read_many=read_many;
    ops->write_many=write_many; ops->context=r;
}
const struct DiskDriver* disk_driver(void) {
    /* No bootstrap disk belongs to this driver. Enumeration only: a generic
     * USB disk must never be rebound to a card-reader callback. */
    static const struct DiskDriver driver={DISK_DRIVER_ABI,DISK_BUS_USB,"RTS5129",0};
    return &driver;
}
int disk_usb_bind(const struct UsbDeviceHost* host) {
    if(!host||host->version!=USB_DEVICE_HOST_VERSION||host->size<USB_DEVICE_HOST_V1_SIZE||
       !host->open||!host->control||!host->bulk||!host->present||!host->delay_ms) return 0;
    if(!lock()) return 0;
    int ok=!usb_host||usb_host==host;
    if(ok) usb_host=host;
    unlock();
    return ok;
}
int disk_enumerate(u32 index,struct DiskBinding* out,struct DiskMedia* media,char name[DISK_NAME_MAX]) {
    if(!out||!media||!name) return RTS_IO;
    if(!usb_host||index>=RTS_READERS) return 0;
    if(!lock()) return RTS_BUSY;
    struct UsbDeviceInfo info;
    zero(&info,sizeof(info));
    int found=usb_host->open(0x0bda,0x0129,index,&info);
    if(found<=0) { unlock(); return found; }
    if(info.vendor!=0x0bda||info.product!=0x0129||!(info.bulk_in&0x80)||
       !(info.bulk_in&15)||(info.bulk_out&0x80)||!(info.bulk_out&15)) { unlock(); return RTS_UNSUPPORTED; }
    struct Reader* r=0;
    for(u32 i=0;i<RTS_READERS;i++) if(readers[i].used&&readers[i].usb.location==info.location) r=&readers[i];
    if(!r) for(u32 i=0;i<RTS_READERS;i++) if(!readers[i].used) { r=&readers[i]; break; }
    if(!r) { unlock(); return RTS_UNSUPPORTED; }
    if(r->used&&r->usb.handle!=info.handle) {
        /* A new handle alone does not confirm retirement of the old DMA. */
        offline(r,RTS_ABSENT);r->faulted=1;
    } else if(!r->used||r->usb.handle!=info.handle) {
        zero(r,sizeof(*r)); r->used=1; r->usb=info;
        r->epoch=1;(void)probe(r,1);
    }
    zero(out,sizeof(*out)); out->id=DISK_ID_INVALID; out->bus=DISK_BUS_USB;
    out->location=RTS_LOCATION_BASE|info.location;
    fill_ops(r,&out->ops); media_info(r,media);
    zero(name,DISK_NAME_MAX); copy(name,"RTS5129 SD",10);
    unlock();
    return 1;
}
int disk_media(u32 location,struct DiskMedia* out) {
    if(!usb_host||!out||!lock()) return 0;
    for(u32 i=0;i<RTS_READERS;i++) if(readers[i].used&&(RTS_LOCATION_BASE|readers[i].usb.location)==location) {
        int e=probe(&readers[i],1);
        media_info(&readers[i],out);
        unlock();
        return !e||e==RTS_ABSENT;
    }
    unlock();
    return 0;
}
int disk_media_state(u32 location,struct DiskMediaState* out,int rescan){
    if(!usb_host||!out||out->size!=sizeof(*out)||!lock())return 0;
    for(u32 i=0;i<RTS_READERS;i++)if(readers[i].used&&(RTS_LOCATION_BASE|readers[i].usb.location)==location){
        (void)probe(&readers[i],rescan!=0);
        out->epoch=readers[i].epoch;media_info(&readers[i],&out->media);
        unlock();return 1;
    }
    unlock();return 0;
}
int disk_media_present(u32 location) {
    /* No lock, USB commands, delays, initialization, or media activation.
     * The bound host's present() must be cached/MMIO-only (as xHCI is).
     * Card-only removal is not visible until a safe card-status observation. */
    if(!usb_host)return -1;
    for(u32 i=0;i<RTS_READERS;i++) {
        struct Reader* r=&readers[i];
        if(!r->used||(RTS_LOCATION_BASE|r->usb.location)!=location)continue;
        if(r->faulted)return -1;
        if(!r->ready)return 0;
        int p=usb_host->present(r->usb.handle);
        return p>0?1:(p<0?-1:0);
    }
    return -1;
}
int rtsx_info(u32 location,struct RtsxInfo* out) {
    if(!out||out->size<RTSX_INFO_V1_SIZE||!lock()) return 0;
    u32 size=out->size>=sizeof(*out)?sizeof(*out):
        out->size>=80U?80U:out->size>=RTSX_INFO_RESPONSE_SIZE?RTSX_INFO_RESPONSE_SIZE:RTSX_INFO_V1_SIZE;
    for(u32 i=0;i<RTS_READERS;i++) {
        struct Reader* r=&readers[i];
        if(!r->used||(RTS_LOCATION_BASE|r->usb.location)!=location) continue;
        struct RtsxInfo info;
        zero(&info,sizeof(info)); info.size=size; info.version=RTSX_INFO_VERSION;
        info.location=location; info.last_error=(int)r->last_error; info.rca=r->rca;
        info.flags=(r->ready?RTSX_INFO_READY:0)|(r->ever_ready?RTSX_INFO_USED:0)|
            (r->faulted?RTSX_INFO_REBOOT_REQUIRED:0)|(r->read_only?RTSX_INFO_READ_ONLY:0)|
            (r->high_capacity?RTSX_INFO_BLOCK_ADDRESSING:0)|r->wp_reasons;
        info.sectors=r->ready?r->sectors:0;
        copy(info.cid,r->cid,16); copy(info.csd,r->csd,16);
        info.response_requested=r->response_requested;info.response_required=r->response_required;
        info.response_actual=r->response_actual;
        info.init_stage=r->init_stage;info.init_command=r->init_command;info.init_error=r->init_error;
        info.init_response_requested=r->init_response_requested;
        info.init_response_required=r->init_response_required;info.init_response_actual=r->init_response_actual;
        copy(out,&info,size);
        unlock(); return 1;
    }
    unlock(); return 0;
}
