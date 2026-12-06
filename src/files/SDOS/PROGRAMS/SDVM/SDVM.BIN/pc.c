#include "sdvm.h"

/* Devices belong to this VM only. No guest port is forwarded to host hardware. */
static u32 mask_size(unsigned n){return n==4?0xffffffffU:(1U<<(n*8))-1;}
static vm_u64 counter(void){u32 lo,hi;__asm__ volatile("rdtsc":"=a"(lo),"=d"(hi));return ((vm_u64)hi<<32)|lo;}
static u32 counter_khz(struct Vm* v){
    if(!v->api->yield)return 0;
    u32 start=v->api->uptime_ms(),elapsed=0;vm_u64 first=counter();
    for(unsigned tries=0;tries<10000000 && elapsed<100;tries++){
        v->api->yield();elapsed=v->api->uptime_ms()-start;
    }
    vm_u64 delta=counter()-first;
    return elapsed>=100 && delta/elapsed<0xffffffffU?(u32)(delta/elapsed):0;
}
vm_u64 vm_pc_enter(struct Vm* v){
    vm_pc_leave(v);
    vm_clock_update(v);
    return v->pc&&v->dev.tsc_khz?v->dev.clock_tsc-v->dev.host_tsc:0;
}
void vm_pc_leave(struct Vm* v){
    vm_u64 now=counter();
    if(v->pc&&v->dev.tsc_khz){
        v->dev.clock_tsc+=now-v->dev.host_tsc;
        v->dev.clock_us=v->dev.clock_tsc/v->dev.tsc_khz*1000+
            (v->dev.clock_tsc%v->dev.tsc_khz)*1000/v->dev.tsc_khz;
    }
    v->dev.host_tsc=now;
}
static int first(u8 n){for(int i=0;i<8;i++)if(n&(1U<<i))return i;return 8;}
static void uart_rx(struct Vm* v,u8 key){unsigned next=(v->dev.key_head+1)%64;if(next!=v->dev.key_tail){v->dev.keys[v->dev.key_head]=key;v->dev.key_head=next;if(v->dev.uart[1]&1)vm_irq_raise(v,4);}}
void vm_key(struct Vm* v,u8 key){
    if(!v->dev.serial_output&&vm_ps2_key(v,key))return;
    uart_rx(v,key); /* BIOS input until a guest driver takes over, or COM1. */
}
void vm_irq_raise(struct Vm* v,unsigned irq){if(irq<16)v->dev.pic[irq/8].irr|=1U<<(irq%8);}
static int pic_next(struct VmPic* p){if(p->init)return -1;int n=first(p->irr&~p->mask);return n<first(p->isr)?n:-1;}
int vm_irq_pending(struct Vm* v) {
    if(!v->pc)return -1;
    if(pic_next(&v->dev.pic[1])>=0)v->dev.pic[0].irr|=4;
    else v->dev.pic[0].irr&=~4U;
    int n=pic_next(&v->dev.pic[0]);if(n<0)return -1;
    if(n==2){int s=pic_next(&v->dev.pic[1]);if(s<0)return -1;return v->dev.pic[1].base+s;}
    return v->dev.pic[0].base+n;
}
void vm_irq_ack(struct Vm* v,int vector) {
    struct VmPic* p=&v->dev.pic[0];int n=vector-p->base;
    if(vector>=v->dev.pic[1].base&&vector<v->dev.pic[1].base+8){
        p->irr&=~4;p->isr|=4;p=&v->dev.pic[1];n=vector-p->base;
    }
    if(n>=0&&n<8){p->irr&=~(1U<<n);p->isr|=1U<<n;}
}
static vm_u64 pit_elapsed(struct Vm* v,struct VmPit* p) {
    vm_u64 us=(!p->gate&&p->mode!=1&&p->mode!=5)?p->paused_us:v->dev.clock_us-p->start;
    return us/1000000*1193182+(us%1000000)*1193182/1000000;
}
static u32 pit_count(struct Vm* v,unsigned n) {
    struct VmPit* p=&v->dev.pit[n];u32 reload=p->reload?p->reload:65536;
    vm_u64 ticks=pit_elapsed(v,p);
    if(p->mode==2)return (reload-ticks%reload)&65535;
    if(p->mode==3)return (reload-(ticks*2)%reload)&65535;
    return (reload-ticks)&65535;
}
static int pit_output(struct Vm* v,struct VmPit* p) {
    vm_u64 ticks=pit_elapsed(v,p);u32 reload=p->reload?p->reload:65536;
    if(p->null_count)return p->mode!=0;
    if(p->mode==0||p->mode==1)return ticks>=reload;
    if(p->mode==2)return !p->gate||ticks%reload!=reload-1;
    if(p->mode==3)return !p->gate||ticks%reload<(reload+1)/2;
    return ticks!=reload;
}
static void pit_latch(struct Vm* v,unsigned n) {
    struct VmPit* p=&v->dev.pit[n];
    if(!p->count_latched){p->latch=pit_count(v,n);p->count_latched=p->access;}
}
static void pit_load(struct Vm* v,unsigned n,u16 value) {
    struct VmPit* p=&v->dev.pit[n];
    p->reload=value;p->start=v->dev.clock_us;p->paused_us=0;p->null_count=0;
    if(n==0)v->dev.ticks=0;
}
static void pit_gate(struct Vm* v,struct VmPit* p,int enabled) {
    if(enabled&&!p->gate){
        p->start=(p->mode==0||p->mode==4)?v->dev.clock_us-p->paused_us:v->dev.clock_us;
    }else if(!enabled&&p->gate)p->paused_us=v->dev.clock_us-p->start;
    p->gate=enabled;
}
void vm_pc_tick(struct Vm* v) {
    if(!v->pc)return;
    u32 now=v->api->uptime_ms(),elapsed=now-v->dev.last_ms;v->dev.last_ms=now;
    /* PIT, BIOS ticks and guest RDTSC share one elapsed-time clock. Excluding
       monitor work stalls BIOS polling loops that exit on nearly every step.
       The PIC below coalesces elapsed ticks instead of queuing a timer storm. */
    if(v->dev.tsc_khz)vm_pc_leave(v);
    else v->dev.clock_us+=(vm_u64)elapsed*1000;
    struct VmPit* p=&v->dev.pit[0];u32 period=p->reload?p->reload:65536;
    vm_u64 elapsed_ticks=pit_elapsed(v,p);
    u32 ticks=p->null_count?0:(u32)(elapsed_ticks/period);
    if(p->mode!=2&&p->mode!=3&&ticks>1)ticks=1;
    if(ticks!=v->dev.ticks){
        /* The PIC has one pending edge, not an unbounded catch-up queue. */
        v->dev.ticks=ticks;
        /* A new edge can be pending while IRQ0 is still in service. */
        if(!(v->dev.pic[0].irr&1))vm_irq_raise(v,0);
    }
    if(v->ram_size>0x470)*(u32*)(v->ram+0x46c)=(u32)(v->dev.clock_us*182/10000000);
    if(!v->display&&now-v->dev.vga_ms>=100){v->dev.vga_ms=now;const u16* video=(const u16*)(v->ram+0xb8000);
        for(unsigned row=0;row<25;row++){int changed=0,last=-1;char line[82];
            for(unsigned col=0;col<80;col++){unsigned at=row*80+col;if(video[at]!=v->dev.vga_old[at])changed=1;v->dev.vga_old[at]=video[at];
                char c=video[at]&255;line[col]=c>=32&&c<127?c:' ';if(line[col]!=' ')last=col;}
            if(changed&&last>=0){line[last+1]='\n';line[last+2]=0;v->api->print(line);}
        }
    }
}
void vm_pc_init(struct Vm* v) {
    vm_zero(&v->dev,sizeof(v->dev));v->dev.pic[0].base=8;v->dev.pic[1].base=0x70;
    v->dev.video_mode=3;
    for(unsigned n=0;n<256;n++){v->dev.palette[n][0]=((n>>5)&7)*9;v->dev.palette[n][1]=((n>>2)&7)*9;v->dev.palette[n][2]=(n&3)*21;}
    if(v->pc)v->dev.tsc_khz=counter_khz(v);
    v->dev.host_tsc=counter();
    /* BIOS bootloaders idle with STI/HLT and expect IRQ0 to keep waking
       them. Masking every IRQ freezes ISOLINUX's automatic countdown. */
    v->dev.pic[0].mask=0xf8;v->dev.pic[1].mask=0xff;
    for(unsigned i=0;i<3;i++){v->dev.pit[i].access=3;v->dev.pit[i].mode=3;v->dev.pit[i].gate=i!=2;}
    v->dev.last_ms=v->api->uptime_ms();v->dev.a20=2;
    vm_ps2_init(v);
    v->dev.rtc[0xa]=0x26;v->dev.rtc[0xb]=2;v->dev.rtc[0xd]=0x80;
    v->dev.rtc[7]=1;v->dev.rtc[8]=1;v->dev.rtc[9]=0x26;v->dev.rtc[0x32]=0x20;
    v->dev.rtc[0x15]=0x80;v->dev.rtc[0x16]=2;
    u32 kb=(u32)(v->ram_size/1024)-1024;if(kb>65535)kb=65535;
    v->dev.rtc[0x17]=v->dev.rtc[0x30]=(u8)kb;v->dev.rtc[0x18]=v->dev.rtc[0x31]=(u8)(kb>>8);
    vm_ata_reset(v);
}
static u8 pic_io(struct VmPic* p,u16 port,int input,u8 data) {
    if(input)return port&1?p->mask:p->read_isr?p->isr:p->irr;
    if(!(port&1)) {
        if(data&0x10){p->init=1;p->icw4=data&1;p->irr=p->isr=0;p->mask=0;}
        else if(data&0x20){int n=(data&0x40)?data&7:first(p->isr);if(n<8)p->isr&=~(1U<<n);}
        else if(data&8){if(data&2)p->read_isr=data&1;}
    } else if(p->init){if(p->init==1)p->base=data&0xf8;p->init++;if(p->init>(p->icw4?3:2))p->init=0;}
    else p->mask=data;
    return 0;
}
static void serial_char(struct Vm* v,u8 c) {
    struct VmPc* d=&v->dev;
    if(d->serial_output){vm_guest_char(v,(char)c);return;}
    /* UART discovery writes test bytes. Do not replace the VGA console with
       an empty serial window until there is evidence of actual text output. */
    if((c<32&&c!='\r'&&c!='\n'&&c!='\t'&&c!=27)||c>=127){d->serial_count=0;return;}
    d->serial_probe[d->serial_count++]=c;
    if(d->serial_count==sizeof(d->serial_probe)){
        d->serial_output=1;
        for(unsigned i=0;i<d->serial_count;i++)vm_guest_char(v,(char)d->serial_probe[i]);
        d->serial_count=0;
    }
}
static u32 port_io(struct Vm* v,u16 port,unsigned size,int input,u32 data) {
    struct VmPc* d=&v->dev;
    /* Advance the counter during polled PIT calibration even between host ticks. */
    if(!d->tsc_khz)d->clock_us++;
    if(port==0xe9){if(!input)vm_guest_char(v,(char)data);return 0;}
    if(port==0x20||port==0x21||port==0xa0||port==0xa1)return pic_io(&d->pic[port>=0xa0],port,input,(u8)data);
    if(port>=0x40&&port<=0x42) {
        struct VmPit* p=&d->pit[port-0x40];
        if(input){
            if(p->status_latched){p->status_latched=0;return p->status;}
            if(p->count_latched){
                u8 b=(u8)(p->latch>>(p->count_latched==2?8:0));
                p->count_latched=p->count_latched==3?2:0;return b;
            }
            u32 n=pit_count(v,port-0x40);u8 b=(u8)(n>>((p->access==2||p->read_phase)?8:0));
            if(p->access==3)p->read_phase^=1;
            return b;}
        if(p->access==1)pit_load(v,port-0x40,data&255);
        else if(p->access==2)pit_load(v,port-0x40,(data&255)<<8);
        else {if(!p->phase)p->write_latch=data&255;else pit_load(v,port-0x40,p->write_latch|((data&255)<<8));p->phase^=1;}
        return 0;
    }
    if(port==0x43){if(!input){unsigned channel=data>>6;
        if(channel==3){for(unsigned n=0;n<3;n++)if(data&(2U<<n)){
            struct VmPit* p=&d->pit[n];
            if(!(data&32))pit_latch(v,n);
            if(!(data&16)&&!p->status_latched){p->status=(pit_output(v,p)<<7)|(p->null_count<<6)|(p->access<<4)|(p->mode<<1);p->status_latched=1;}
        }}else {struct VmPit* p=&d->pit[channel];
            if(!(data&0x30))pit_latch(v,channel);
            else {p->access=(data>>4)&3;p->mode=(data>>1)&7;if(p->mode>=6)p->mode-=4;
                p->phase=p->read_phase=p->count_latched=p->status_latched=0;p->null_count=1;}
        }}return 0;}
    if(port==0x61){if(!input){pit_gate(v,&d->pit[2],data&1);d->port61=data;}
        return (d->port61&15)|((d->clock_us/15&1)?16:0)|(pit_output(v,&d->pit[2])?32:0);}
    if(port==0x70){if(!input)d->cmos_index=data&127;return d->cmos_index;}
    if(port==0x71){
        if(!input){d->rtc[d->cmos_index]=data;return 0;}
        unsigned n=d->cmos_index;
        if(n==0xa)return (d->rtc[n]&127)|((d->clock_us%1000000>=998000)?128:0);
        if(n==0||n==2||n==4){u32 seconds=d->clock_us/1000000;u32 val=n==0?seconds%60:n==2?seconds/60%60:seconds/3600%24;return d->rtc[0xb]&4?val:(val/10<<4)|(val%10);}
        return d->rtc[n];
    }
    if(port==0x92){if(!input)d->a20=data&2;return d->a20;}
    if(port==0x80||port==0xed)return 0;
    if(port==0x64||port==0x60)return vm_ps2_io(v,port,input,(u8)data);
    if(port==0xcf8){if(!input)d->pci_address=data;return d->pci_address;}
    if(port==0x1ce||port==0x1cf||port==0x1d0)return vm_video_port(v,port,input,data);
    if(port>=0xcfc&&port<=0xcff){
        u32 address=d->pci_address,reg=address&0xfc,value=0xffffffffU;
        if((address&0x80ffff00U)==0x80001000U)
            return vm_video_pci(v,reg,(port-0xcfc)*8,size,input,data);
        if((address&0x80ffff00U)==0x80000000U){value=0;if(reg==0)value=0x12378086;if(reg==8)value=0x06000000;}
        if((address&0x80ffff00U)==0x80000800U){value=0;if(reg==0)value=0x70008086;if(reg==8)value=0x06010000;if(reg==12)value=0x00800000;}
        if((address&0x80ffff00U)==0x80000900U){ /* bus 0, device 1, function 1: PIIX IDE, legacy PIO */
            value=0;if(reg==0)value=0x70108086;if(reg==4)value=1;if(reg==8)value=0x01010000;if(reg==0x3c)value=0x0000010e;if(reg==0x40)value=0x80008000;
        }
        return (value>>((port-0xcfc)*8))&mask_size(size);
    }
    if((port>=0x1f0&&port<=0x1f7)||port==0x3f6)return vm_ata_io(v,port,size,input,data);
    if(port>=0x3f8&&port<=0x3ff) {
        unsigned r=port-0x3f8;
        if(input){int pending=d->key_head!=d->key_tail;
            if(r==5)return 0x60|pending;
            if(r==6)return d->uart[4]&16?((d->uart[4]&2)<<3)|((d->uart[4]&1)<<5)|((d->uart[4]&4)<<4)|((d->uart[4]&8)<<4):0xb0;
            if(r==2){if(pending&&(d->uart[1]&1))return 4;if(d->uart_tx_pending&&(d->uart[1]&2)){d->uart_tx_pending=0;return 2;}return 1;}
            if(r==0&&!(d->uart[3]&0x80)){if(!pending)return 0;u8 key=d->keys[d->key_tail];d->key_tail=(d->key_tail+1)%64;return key;}
            return d->uart[r];}
        if(r==0&&!(d->uart[3]&0x80)){if(d->uart[4]&16)uart_rx(v,(u8)data);else serial_char(v,(u8)data);d->uart_tx_pending=1;}
        else d->uart[r]=data;
        if(r==1&&!(d->uart[3]&0x80)&&(data&2))d->uart_tx_pending=1;
        if((d->uart[1]&1)&&d->key_head!=d->key_tail)vm_irq_raise(v,4);
        if((d->uart[1]&2)&&d->uart_tx_pending)vm_irq_raise(v,4);
        return 0;
    }
    if(port==0x3d4){if(!input)d->crtc_index=data;return d->crtc_index;}
    if(port==0x3d5){if(!input){if(d->crtc_index==14)d->cursor=(d->cursor&255)|(data<<8);if(d->crtc_index==15)d->cursor=(d->cursor&0xff00)|(data&255);}return d->crtc_index==14?d->cursor>>8:d->cursor&255;}
    if(port==0x3c8){if(!input){d->dac_index=data;d->dac_part=0;}return d->dac_index;}
    if(port==0x3c9){u8* p=&d->palette[d->dac_index][d->dac_part];u8 result=*p;if(!input)*p=data&63;if(++d->dac_part==3){d->dac_part=0;d->dac_index++;}return result;}
    if(port==0x3da)return (d->clock_us/1000)%16<2?8:0;
    if(port>=0x3b0&&port<=0x3df)return 0;
    /* An unimplemented PC device floats high; writes are discarded, never forwarded. */
    return mask_size(size);
}
static vm_u64 phys_entry(struct Vm* v,vm_u64 at,unsigned size){vm_u64 n=0;if(at>v->ram_size||size>v->ram_size-at)return 0;vm_copy(&n,v->ram+(usize)at,size);return n;}
u8* vm_linear(struct Vm* v,vm_u64 address,usize size,int write) {
    vm_u64 pa=address;
    if(v->cr0&0x80000000U) {
        if(v->efer&0x400)return 0; /* this PC milestone is 32-bit */
        vm_u64 pde,pte;
        if(v->cr4&32){vm_u64 pdpte=phys_entry(v,(v->cr3&~31ULL)+((address>>30)&3)*8,8);if(!(pdpte&1))return 0;
            pde=phys_entry(v,(pdpte&0xfffff000ULL)+((address>>21)&511)*8,8);
            if(!(pde&1)||(write&&!(pde&2)))return 0;
            if(pde&128)pa=(pde&0xffe00000ULL)+(address&0x1fffff);
            else {pte=phys_entry(v,(pde&0xfffff000ULL)+((address>>12)&511)*8,8);if(!(pte&1)||(write&&!(pte&2)))return 0;pa=(pte&0xfffff000ULL)+(address&4095);}
        } else {pde=phys_entry(v,(v->cr3&~4095ULL)+((address>>22)&1023)*4,4);if(!(pde&1)||(write&&!(pde&2)))return 0;
            if((pde&128)&&(v->cr4&16))pa=(pde&0xffc00000ULL)+(address&0x3fffff);
            else {pte=phys_entry(v,(pde&0xfffff000ULL)+((address>>12)&1023)*4,4);if(!(pte&1)||(write&&!(pte&2)))return 0;pa=(pte&0xfffff000ULL)+(address&4095);}}
        if(size>4096-(address&4095))return 0;
    }
    if(pa>v->ram_size||size>v->ram_size-pa||(write&&pa<0x100000&&pa+size>0xf0000))return 0;
    return v->ram+(usize)pa;
}
int vm_io(struct Vm* v,u16 port,unsigned size,int input,int string,int rep,unsigned address_bits,vm_u64 segment) {
    vm_u64 linear=v->cs+v->rip;
    if(!input&&!string&&size==1&&port==0xe0&&linear>=0xf0000&&linear<0xf1000&&!(linear&15))return vm_bios(v,(unsigned)(linear-0xf0000)/16);
    if(!v->pc&&port!=0xe9){v->failure="Unsupported guest IO port (no physical IO passthrough).";return 0;}
    if(size!=1&&size!=2&&size!=4){v->failure="Invalid guest IO size.";return 0;}
    if(!string){u32 n=port_io(v,port,size,input,(u32)v->regs.ax&mask_size(size))&mask_size(size);if(input)v->regs.ax=size==4?n:(v->regs.ax&~(vm_u64)mask_size(size))|n;return 1;}
    vm_u64 mask=address_bits==16?65535:0xffffffffU,count=rep?v->regs.cx&mask:1;
    /* Bound REP work; re-enter at the same instruction for the remaining items. */
    vm_u64 n=count>4096?4096:count;vm_u64* index=input?&v->regs.di:&v->regs.si;
    for(vm_u64 i=0;i<n;i++) {
        u8* p=vm_linear(v,segment+(*index&mask),size,input);if(!p){v->failure="Guest string IO buffer is not mapped RAM.";return 0;}
        u32 value=0;if(!input)vm_copy(&value,p,size);value=port_io(v,port,size,input,value);if(input)vm_copy(p,&value,size);
        *index=(*index&~mask)|((*index+((v->flags&0x400)?-(vm_u64)size:size))&mask);
    }
    if(rep)v->regs.cx=(v->regs.cx&~mask)|((count-n)&mask);
    if(n<count)v->instruction_length=0;
    return 1;
}
void vm_cpuid(struct Vm* v) {
    u32 leaf=v->regs.ax;v->regs.ax=v->regs.bx=v->regs.cx=v->regs.dx=0;
    if(leaf==0){v->regs.ax=v->dev.tsc_khz?0x15:1;v->regs.bx=0x756e6547;v->regs.dx=0x49656e69;v->regs.cx=0x6c65746e;}
    /* Report the measured rate of the same TSC the guest actually reads. */
    if(leaf==0x15&&v->dev.tsc_khz){v->regs.ax=1;v->regs.bx=v->dev.tsc_khz;v->regs.cx=1000;}
    if(leaf==1){v->regs.ax=0x663;v->regs.cx=1U<<31;v->regs.dx=(1U<<0)|(1U<<3)|(1U<<4)|(1U<<5)|(1U<<6)|(1U<<8)|(1U<<15)|(1U<<23)|(1U<<24)|(1U<<25)|(1U<<26);}
    if(leaf==0x40000000){
        if(v->pc&&v->dev.tsc_khz){v->regs.ax=0x40000001;v->regs.bx=0x4b4d564b;v->regs.cx=0x564b4d56;v->regs.dx=0x4d;}
        else {v->regs.ax=0x40000000;v->regs.bx=0x4d564453;v->regs.cx=0x696e6f4d;v->regs.dx=0x20726f74;}
    }
    /* All device operations complete synchronously in the monitor: no legacy
       port-80 bus delay is needed between them. */
    if(leaf==0x40000001&&v->pc&&v->dev.tsc_khz)v->regs.ax=(1U<<1)|(1U<<3)|(1U<<24);
    if(leaf==0x80000000U)v->regs.ax=0x80000008U;
    if(leaf==0x80000001U)v->regs.dx=1U<<20; /* NX, but no long mode / nested virtualization */
    if(leaf==0x80000008U)v->regs.ax=0x2020;
}
