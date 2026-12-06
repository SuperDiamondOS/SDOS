#ifndef SDVM_H
#define SDVM_H
#include "user_api.h"
typedef unsigned long long vm_u64;
#define VM_VIDEO_BYTES (8U*1024U*1024U)
struct VmVideo {u32 base;u16 index,reg[11],mode,command;int bar_probe;};
struct VmPic {u8 mask,irr,isr,base,init,icw4,read_isr;};
struct VmPit {
    u32 reload,latch;u16 write_latch;
    u8 access,phase,read_phase,mode,count_latched,status_latched,status,null_count,gate;
    vm_u64 start,paused_us;
};
struct VmAta {u8 regs[8],control,packet[12];u8 data[2048];u32 length,at,lba,blocks;u8 packet_at,packet_mode,sense,writing;};
struct VmKeyboard {
    u8 queue[64],head,count,command_byte,output_port;
    u8 controller_pending,keyboard_pending,last_command;
    u8 scan_set,scanning,leds,typematic;
};
struct VmPc {
    struct VmPic pic[2];struct VmPit pit[3];
    struct VmKeyboard keyboard;
    u8 cmos_index,port61,a20,uart[8],rtc[128];
    u32 ticks,last_ms,pci_address,tsc_khz;vm_u64 clock_us,clock_tsc,host_tsc;
    vm_u64 clock_msr,wall_msr;u32 clock_version,wall_version;
    u16 cursor;u8 crtc_index;
    struct VmAta ata;u16 vga_old[2000];u32 vga_ms;
    u8 keys[64],uart_tx_pending,serial_output,serial_count,serial_probe[16];unsigned key_head,key_tail;
    u8 video_mode,dac_index,dac_part,palette[256][3];
};

struct VmRegs {vm_u64 ax,bx,cx,dx,si,di,bp,r8,r9,r10,r11,r12,r13,r14,r15;};
struct Vm {
    const struct KernelApi* api;
    u8* ram;usize ram_size;
    u8* disk;usize disk_size;
    char cdrom[256];usize cdrom_size;u32 cd_boot_lba;
    int pc,halted,key_capture;struct VmPc dev;
    vm_u64 cr0,cr2,cr3,cr4,efer;u32 cs_access;
    vm_u64 segments[6],debug[8],pat,sysenter[3];u32 event,event_error;
    struct VmRegs regs;
    vm_u64 rip,rsp,flags,cs,ss,ds,es;
    vm_u64 qualification;
    u32 instruction_length,instruction_info;
    int dirty,stopped;const char* failure;
    u32 exits;
    void* display;
    struct VmVideo video;
    vm_u64 read_error_offset;usize read_error_size,read_error_got;
    int read_error_code;u32 read_retries;
};
struct VmOptions {
    char disk[256],save[256],create[256],cdrom[256];
    usize memory,size;u32 timeout;
    int info,demo,help,accel,linux_boot,window;char append[1024];
};
/* Zero is the internal sentinel for the explicit -timeout inf option. */
static inline int vm_timeout_expired(u32 start,u32 now,u32 seconds) {
    return seconds && (u32)(now-start)>=seconds*1000U;
}
void vm_zero(void* p,usize n);
void vm_copy(void* d,const void* s,usize n);
void vm_hex(const struct KernelApi* api,vm_u64 n);
int vm_parse(const char* line,struct VmOptions* out,const char** error);
int vm_path(const char* path);
int vm_bios(struct Vm* vm,unsigned vector);
void vm_boot(struct Vm* vm);
void vm_demo_disk(u8* disk);
const char* vmx_probe(const struct KernelApi* api,int verbose);
int vmx_run(struct Vm* vm,u32 timeout);
const char* svm_probe(const struct KernelApi* api,int verbose);
int svm_run(struct Vm* vm,u32 timeout);
const char* vm_probe(const struct KernelApi* api,int requested,int verbose,int* chosen);
int vm_cd_read(struct Vm* v,vm_u64 offset,void* data,usize count);
int vm_cd_boot(struct Vm* v);
int vm_linux_boot(struct Vm* v,const char* command,int rescue);
void vm_pc_init(struct Vm* v);
void vm_pc_tick(struct Vm* v);
vm_u64 vm_pc_enter(struct Vm* v);
void vm_pc_leave(struct Vm* v);
void vm_clock_update(struct Vm* v);
int vm_clock_msr(struct Vm* v,u32 msr,int write,vm_u64* value);
void vm_key(struct Vm* v,u8 key);
void vm_ps2_init(struct Vm* v);
int vm_ps2_key(struct Vm* v,u8 key);
u8 vm_ps2_io(struct Vm* v,u16 port,int input,u8 data);
int vm_irq_pending(struct Vm* v);
void vm_irq_ack(struct Vm* v,int vector);
void vm_irq_raise(struct Vm* v,unsigned irq);
int vm_io(struct Vm* v,u16 port,unsigned size,int input,int string,int rep,unsigned address_bits,vm_u64 segment);
void vm_cpuid(struct Vm* v);
u32 vm_ata_io(struct Vm* v,u16 port,unsigned size,int input,u32 value);
void vm_ata_reset(struct Vm* v);
u8* vm_linear(struct Vm* v,vm_u64 address,usize size,int write);
int vm_display_open(struct Vm* v);
void vm_display_close(struct Vm* v);
int vm_input(struct Vm* v);
int vm_keyboard_open(struct Vm* v);
void vm_keyboard_close(struct Vm* v);
int vm_keyboard_poll(struct Vm* v);
void vm_guest_char(struct Vm* v,char c);
void vm_read_report(struct Vm* v);
void vm_video_init(struct Vm* v,int enabled);
usize vm_usable_ram(const struct Vm* v);
int vm_video_active(const struct Vm* v);
int vm_video_bios(struct Vm* v);
u32 vm_video_port(struct Vm* v,u16 port,int input,u32 value);
u32 vm_video_pci(struct Vm* v,unsigned reg,unsigned shift,unsigned size,int input,u32 value);
u32 vm_video_pixel(const struct Vm* v,unsigned x,unsigned y);
#endif
