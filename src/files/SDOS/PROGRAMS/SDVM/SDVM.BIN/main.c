#include "sdvm.h"
void vm_zero(void* p,usize n){u8* b=p;while(n--)*b++=0;}
void vm_copy(void* d,const void* s,usize n){u8* a=d;const u8* b=s;while(n--)*a++=*b++;}
void vm_hex(const struct KernelApi* a,vm_u64 n) {
    const char* h="0123456789ABCDEF";a->print("0x");
    for(int i=15;i>=0;i--)a->put_char(h[(n>>(i*4))&15]);
}
static int eq(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int token(const char** line,char* out,usize cap) {
    const char* p=*line;usize n=0;char quote=0;
    while(*p==' '||*p=='\t')p++;
    if(!*p){*out=0;*line=p;return 0;}
    if(*p=='"'||*p=='\'')quote=*p++;
    while(*p&&(quote?*p!=quote:*p!=' '&&*p!='\t')) {
        if(n+1>=cap)return -1;
        out[n++]=*p++;
    }
    if(quote){if(*p!=quote)return -1;p++;if(*p&&*p!=' '&&*p!='\t')return -1;}
    out[n]=0;*line=p;return 1;
}
static int amount(const char* s,usize* out,int memory) {
    usize n=0;int digits=0;
    while(*s>='0'&&*s<='9') {
        if(n>(0xffffffffU-(unsigned)(*s-'0'))/10)return 0;
        n=n*10+(*s++-'0');digits++;
    }
    usize scale=memory?1048576:1;
    if(*s=='M'||*s=='m'){scale=1048576;s++;}
    else if(*s=='K'||*s=='k'){scale=1024;s++;}
    if(*s||!digits||n>0xffffffffU/scale)return 0;
    *out=n*scale;return 1;
}
int vm_path(const char* p) {
    if(!p||p[0]!='/'||!p[1])return 0;
    /* Only ordinary FAT files, never synthetic device nodes or raw disks. */
    char component[256];usize n=0;unsigned index=0;
    for(p++; ;p++) {
        if(*p=='/'||!*p) {
            component[n]=0;
            if(!n||eq(component,".")||eq(component,".."))return 0;
            if(!index&&eq(component,"DEV"))return 0;
            index++;n=0;if(!*p)break;
        } else {
            unsigned char c=*p;
            if(c<32||c==':'||c=='\\'||c=='*'||c=='?'||n+1>=sizeof(component))return 0;
            component[n++]=c>='a'&&c<='z'?c-32:c;
        }
    }
    return 1;
}
int vm_parse(const char* line,struct VmOptions* o,const char** error) {
    vm_zero(o,sizeof(*o));o->memory=16*1048576;o->size=16*1048576;o->timeout=10;
    char key[256],value[1024];int result;
    if(!line)line="";
    while((result=token(&line,key,sizeof(key)))>0) {
        if(eq(key,"-help")||eq(key,"--help")||eq(key,"?")){o->help=1;continue;}
        if(eq(key,"-info")){o->info=1;continue;}
        if(eq(key,"-demo")){o->demo=1;continue;}
        if(eq(key,"-gui")){o->window=1;continue;}
        if(eq(key,"-enable-kvm")){*error="SDVM uses native VT-x/AMD-V, not Linux KVM. Use -accel auto.";return 0;}
        if(token(&line,value,sizeof(value))!=1){*error="Missing/oversized option value or unmatched quote.";return 0;}
        if(eq(key,"-hda")||eq(key,"-save")||eq(key,"-create")||eq(key,"-cdrom")) {
            usize length=0;while(value[length])length++;if(length>=256){*error="Image path exceeds 255 bytes.";return 0;}
            if(!vm_path(value)){*error="Use an absolute regular-file path; /dev and dot components are forbidden.";return 0;}
            char* dst=eq(key,"-hda")?o->disk:eq(key,"-save")?o->save:eq(key,"-cdrom")?o->cdrom:o->create;
            if(*dst){*error="Duplicate file option.";return 0;}
            usize n=0;while(value[n]){dst[n]=value[n];n++;}dst[n]=0;
        } else if(eq(key,"-m")) {
            if(!amount(value,&o->memory,1)||o->memory<2*1048576||o->memory>512*1048576||o->memory%4096){*error="Guest RAM must be 2..512 MiB, page aligned.";return 0;}
        } else if(eq(key,"-size")) {
            if(!amount(value,&o->size,1)||o->size<512||o->size>128*1048576||o->size%512){*error="Disk size must be 512 bytes..128 MiB, sector aligned (e.g. 16M).";return 0;}
        } else if(eq(key,"-timeout")) {
            if(eq(value,"inf")){o->timeout=0;continue;}
            usize t;if(!amount(value,&t,0)||t<1||t>3600){*error="Timeout must be 1..3600 seconds or inf.";return 0;}o->timeout=(u32)t;
        } else if(eq(key,"-bios")) {
            if(!eq(value,"builtin")){*error="Only -bios builtin exists. EFI/OVMF and external BIOS ROMs are not implemented.";return 0;}
        } else if(eq(key,"-accel")) {
            if(eq(value,"auto"))o->accel=0;else if(eq(value,"vmx"))o->accel=1;else if(eq(value,"svm"))o->accel=2;
            else {*error="Use -accel auto, vmx (Intel VT-x), or svm (AMD-V).";return 0;}
        } else if(eq(key,"-display")){if(eq(value,"window"))o->window=1;else if(eq(value,"text"))o->window=0;else {*error="Use -display window or text.";return 0;}}
        else if(eq(key,"-boot")){if(eq(value,"linux"))o->linux_boot=1;else if(eq(value,"rescue"))o->linux_boot=2;else if(eq(value,"cd")||eq(value,"disk"))o->linux_boot=0;else {*error="Use -boot cd (El Torito), disk (MBR), linux (normal Slax), or rescue.";return 0;}}
        else if(eq(key,"-append")){usize n=0;while((o->append[n]=value[n]))n++;}
        else {*error="Unknown option. Run SDVM -help.";return 0;}
    }
    if(result<0){*error="Oversized argument or unmatched quote.";return 0;}
    if((o->linux_boot||o->append[0])&&!o->cdrom[0]){*error="-boot linux/rescue and -append require -cdrom.";return 0;}
    if(o->append[0]&&!o->linux_boot){*error="-append requires -boot linux or rescue.";return 0;}
    if((o->demo&&(o->disk[0]||o->cdrom[0]))||(o->create[0]&&(o->disk[0]||o->demo||o->save[0]||o->cdrom[0]))||(o->cdrom[0]&&(o->disk[0]||o->save[0]))) {
        *error="Choose one boot source: -create, -demo, -hda, or read-only -cdrom (no -save).";return 0;
    }
    return 1;
}
static void help(const struct KernelApi* a) {
    a->print("SDVM 0.3 - experimental hardware-virtualized PC\n"
      "SDVM -info\n"
      "SDVM -create /guest.img -size 16M\n"
      "SDVM -demo [-save /demo.img]\n"
      "SDVM -hda /guest.img [-m 16] [-timeout 10] [-save /result.img]\n"
      "SDVM -cdrom /slax.iso -m 256 -timeout 600\n"
      "Add -boot linux for normal Slax text boot (use -m 512).\n"
      "-boot rescue explicitly selects the initramfs shell.\n"
      "-append 'kernel command line' overrides Linux boot arguments.\n"
      "Options: -accel auto|vmx|svm -bios builtin; quoted paths accepted.\n"
      "-display window (or -gui): movable VGA/serial window; default is text.\n"
      "-boot cd executes the ISO bootloader; -hda executes the actual MBR.\n"
      "Intel VT-x/EPT or AMD-V/nested paging required; no CPU emulation.\n"
      "BIOS CD boot is experimental; EFI and full PC compatibility are not available.\n"
      "Guest disk writes stay in RAM. -save writes a NEW file on clean stop.\n"
      "-create makes a blank raw disk, not a formatted/bootable filesystem.\n"
      "Right Ctrl+Esc stops; plain Esc goes to the guest.\n"
      "-timeout 1..3600 seconds (default 10), or -timeout inf for no limit.\n"
      "No physical devices passed through.\n");
}
static int save_new(const struct KernelApi* a,const char* path,const u8* data,usize size) {
    if(a->fs_is_file(path)||a->fs_is_dir(path)){a->print("Refusing to overwrite existing output.\n");return 0;}
    usize done=0;
    while(done<size) {
        usize n=size-done;if(n>FS_IO_MAX)n=FS_IO_MAX;
        int rc=done?a->fs_append_file(path,data+done,n):a->fs_write_file(path,data,n);
        if(rc<0){a->print("Write failed; output may be partial. Input disk was not modified.\n");return 0;}
        done+=n;a->yield();
    }
    a->print("Saved raw disk: ");a->print(path);a->print("\n");return 1;
}
void app_main(const struct KernelApi* a) {
    struct VmOptions o;const char* error=0;
    if(!vm_parse(a->get_command_line(),&o,&error)){a->print("SDVM: ");a->print(error);a->print("\n");return;}
    if(o.help||(!o.info&&!o.demo&&!o.disk[0]&&!o.create[0]&&!o.cdrom[0])){help(a);return;}
    int backend=0;
    if(o.info){error=vm_probe(a,o.accel,1,&backend);a->print(error?error:"Hardware backend prerequisites satisfied (not an execution self-test).");a->print("\n");return;}
    if(o.create[0]) {
        if(a->fs_is_file(o.create)||a->fs_is_dir(o.create)){a->print("SDVM: output already exists.\n");return;}
        u8* zeros=a->mem_alloc(FS_IO_MAX);if(!zeros){a->print("SDVM: out of memory.\n");return;}
        vm_zero(zeros,FS_IO_MAX);usize done=0;
        while(done<o.size) {
            usize n=o.size-done;if(n>FS_IO_MAX)n=FS_IO_MAX;
            if((done?a->fs_append_file(o.create,zeros,n):a->fs_write_file(o.create,zeros,n))<0)break;
            done+=n;a->yield();
        }
        a->mem_free(zeros);a->print(done==o.size?"SDVM: blank raw disk created.\n":"SDVM: disk creation failed; partial output retained.\n");return;
    }
    if(o.save[0]&&(a->fs_is_file(o.save)||a->fs_is_dir(o.save))){a->print("SDVM: save target already exists; refusing overwrite.\n");return;}
    error=vm_probe(a,o.accel,0,&backend);if(error){a->print("SDVM: ");a->print(error);a->print("\n");return;}
    struct Vm v;vm_zero(&v,sizeof(v));v.api=a;v.ram_size=o.memory;v.disk_size=1024;
    v.pc=!o.demo;vm_copy(v.cdrom,o.cdrom,sizeof(v.cdrom));
    if(o.cdrom[0]&&(a->fs_get_file_size(v.cdrom,&v.cdrom_size)<0||v.cdrom_size<65536||v.cdrom_size%2048)) {a->print("SDVM: CD image must be a readable, 2048-byte aligned ISO file.\n");return;}
    if(!o.cdrom[0]&&!o.demo&&(a->fs_get_file_size(o.disk,&v.disk_size)<0||v.disk_size<512||v.disk_size>128*1048576||v.disk_size%512)) {
        a->print("SDVM: disk must be an existing sector-aligned raw image, 512 bytes..128 MiB.\n");return;
    }
    void* allocation=a->mem_alloc(v.ram_size+4095);v.disk=a->mem_alloc(v.disk_size);
    if(!allocation||!v.disk){a->print("SDVM: out of memory.\n");goto done;}
    v.ram=(u8*)(((usize)allocation+4095)&~(usize)4095);vm_zero(v.ram,v.ram_size);vm_zero(v.disk,v.disk_size);
    if(o.demo)vm_demo_disk(v.disk);
    else if(!o.cdrom[0])for(usize at=0;at<v.disk_size;) {
        usize n=v.disk_size-at,got=0;if(n>FS_IO_MAX)n=FS_IO_MAX;
        if(a->fs_read_area(o.disk,at,v.disk+at,n,&got)<0||got!=n){a->print("SDVM: image read failed.\n");goto done;}
        at+=n;a->yield();
    }
    if(!o.cdrom[0]&&(v.disk[510]!=0x55||v.disk[511]!=0xaa)){a->print("SDVM: no BIOS boot signature 55 AA in sector zero.\n");goto done;}
    vm_boot(&v);vm_pc_init(&v);
    vm_video_init(&v,o.window);
    if(o.cdrom[0]&&!o.linux_boot&&!vm_cd_boot(&v)){a->print(v.failure);a->print("\n");goto done;}
    if(o.linux_boot&&!vm_linux_boot(&v,o.append,o.linux_boot==2)){a->print(v.failure);a->print("\n");goto done;}
    a->print(backend==1?"SDVM: entering VT-x guest; Right Ctrl+Esc stops. Input image is read-only.\n":"SDVM: entering AMD-V guest; Right Ctrl+Esc stops. Input image is read-only.\n");
    if(!o.timeout)a->print("SDVM: no time limit; Right Ctrl+Esc or the window X stops the guest.\n");
    if(o.window&&!vm_display_open(&v)){a->print("SDVM: could not create a managed window.\n");goto done;}
    if(!vm_keyboard_open(&v)){vm_display_close(&v);a->print(v.failure);a->print("\n");goto done;}
    int result=backend==1?vmx_run(&v,o.timeout):svm_run(&v,o.timeout);
    vm_keyboard_close(&v);
    vm_display_close(&v);
    if(result) {
        a->print("\nSDVM: guest stopped. VM exits: ");vm_hex(a,v.exits);a->print("\n");
        if(o.save[0])save_new(a,o.save,v.disk,v.disk_size);
        else if(v.dirty)a->print("Guest disk changes discarded (use -save for a new .img).\n");
    } else {a->print("\nSDVM: ");a->print(v.failure?v.failure:"VM failed");a->print("\nNo disk saved.\n");}
done:
    vm_keyboard_close(&v);
    vm_read_report(&v);
    if(allocation)a->mem_free(allocation);
    if(v.disk)a->mem_free(v.disk);
}
