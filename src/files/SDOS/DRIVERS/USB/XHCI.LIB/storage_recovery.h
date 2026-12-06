#ifndef SDOS_XHCI_STORAGE_RECOVERY_H
#define SDOS_XHCI_STORAGE_RECOVERY_H
/* One original root port, one pinned BOT transport. Never reset the controller.
   A completed Disable Slot is the ownership barrier for all storage DMA. */
enum StorageRecoveryPhase {
    SR_NONE, SR_LIVE, SR_RETIRE, SR_DRAIN, SR_WAIT, SR_RESET_WAIT, SR_SETTLE,
    SR_ADDRESS, SR_HEAD, SR_MPS, SR_DEVICE, SR_LANG, SR_SERIAL, SR_CONFIG_HEAD,
    SR_CONFIG, SR_ENDPOINTS, SR_SET_CONFIG, SR_TUR, SR_CAPACITY, SR_CANDIDATE,
    SR_REJECTED, SR_UNSAFE
};
static enum StorageRecoveryPhase g_storage_phase;
static u32 g_storage_port,g_storage_command_epoch,g_storage_guard,g_storage_probe_length;
static u32 g_storage_reset_bit,g_storage_config_length,g_storage_new_mps;
static u16 g_storage_language;
static struct DiskRecoveryInfo g_storage_original,g_storage_candidate;

static inline int storage_port_reserved(u32 port) {return port&&port==g_storage_port;}
static int storage_unsafe(void) {
    g_storage_phase=SR_UNSAFE;g_status=USB_HOST_STATUS_CONTROLLER;
    g_error_stage="USB recovery unsafe; storage DMA quarantined";return -1;
}
static void storage_io_failed(void) {
    g_status=USB_HOST_STATUS_CONTROLLER;
    memory_set(&g_storage_candidate,0,sizeof(g_storage_candidate));
    if(g_storage_phase!=SR_UNSAFE)g_storage_phase=SR_RETIRE;
    g_error_stage="USB storage lost; verification required";
}
static int storage_present(u32 location) {
    if(location||!g_storage_port||!g_operational||!g_controller_ready)return -1;
    if(g_storage_phase==SR_UNSAFE)return -1;
    if(mmio_read32(g_operational,4)&(XHCI_STS_HALTED|(1U<<2)|(1U<<12)))return storage_unsafe();
    u32 port=mmio_read32(g_operational,0x400+(g_storage_port-1)*16);
    if(g_storage_phase==SR_LIVE||g_storage_phase==SR_CANDIDATE||g_storage_phase==SR_REJECTED) {
        if((port&(XHCI_PORT_CCS|XHCI_PORT_PED))!=(XHCI_PORT_CCS|XHCI_PORT_PED)||
           (port&(1U<<17)))storage_io_failed();
    }
    /* A candidate is present for FAT verification, but not ordinary I/O. */
    return g_storage_phase==SR_LIVE||g_storage_phase==SR_CANDIDATE;
}
static int storage_io_allowed(void) {
    return g_storage_phase==SR_LIVE&&!g_storage_dma_blocked&&!g_sync_active&&
        !xhci_hid_busy()&&storage_present(0)==1&&g_storage_phase==SR_LIVE;
}
static void storage_info_base(struct DiskRecoveryInfo* info) {
    memory_set(info,0,sizeof(*info));
    info->media.disk_class=STORAGE_REMOVABLE;info->media.medium=STORAGE_MEDIUM_USB;
    info->media.flags=STORAGE_CAPACITY_KNOWN;info->media.native_sector_bytes=512;
    info->media.sectors=g_sector_count;
    info->identity_size=16;info->identity[0]=1;
    for(u32 i=0;i<6;i++)info->identity[2+i]=g_device_descriptor[8+i];
    for(u32 i=0;i<4;i++)info->identity[8+i]=(u8)(g_sector_count>>(i*8));
}
static int storage_string(u8 index,u16 language) {
    struct UsbSetup setup={0x80,USB_REQ_GET_DESCRIPTOR,(u16)(0x300|index),language,128};
    return xhci_control(&setup,g_config_descriptor,128);
}
static int storage_language(void) {
    if(g_control_actual<4||g_config_descriptor[1]!=3||g_config_descriptor[0]<4||
       (g_config_descriptor[0]&1))return 0;
    g_storage_language=(u16)(g_config_descriptor[2]|((u16)g_config_descriptor[3]<<8));
    return g_storage_language!=0;
}
static int storage_serial(struct DiskRecoveryInfo* info) {
    u32 bytes=g_config_descriptor[0];
    if(bytes<4||bytes>98||(bytes&1)||g_control_actual<bytes||g_config_descriptor[1]!=3)return 0;
    u32 length=(bytes-2)/2;
    /* Preserve the complete serial, not a prefix/hash or invented identifier.
       Non-ASCII or >48-character serials fail closed for automatic recovery. */
    for(u32 i=0;i<length;i++) {
        u8 c=g_config_descriptor[2+i*2];
        if(c<33||c>126||g_config_descriptor[3+i*2])return 0;
    }
    info->identity[1]=(u8)length;info->identity_size=16+length;
    for(u32 i=0;i<length;i++)info->identity[16+i]=g_config_descriptor[2+i*2];
    return 1;
}
static void storage_recovery_seed(void) {
    g_storage_port=g_port_id;g_storage_phase=SR_LIVE;
    g_storage_command_epoch=g_command_timeout_epoch;
    g_storage_probe_length=g_descriptor_probe_length?g_descriptor_probe_length:8;
    storage_info_base(&g_storage_original);
    g_recovery_wait_ms=100;
    int identity=g_device_descriptor[16]&&storage_string(0,0)&&storage_language()&&
        storage_string(g_device_descriptor[16],g_storage_language)&&storage_serial(&g_storage_original);
    g_recovery_wait_ms=0;
    /* The original disk can boot without a serial, but cannot auto-resume on
       VID/PID+capacity alone. Its real descriptor metadata is still cached. */
    if(!identity)g_error_stage="USB reconnect unsupported: complete ASCII serial required";
}
static int storage_reject(const char* reason) {
    g_storage_phase=SR_REJECTED;g_status=USB_HOST_STATUS_CONTROLLER;g_error_stage=reason;return -1;
}
static int storage_drain_events(void) {
    struct XhciTrb event;
    for(u32 n=0;n<XHCI_EVENT_TRBS;n++) {
        if(!next_event(&event,1))return 1;
        (void)xhci_hid_event(&event);
    }
    return 0;
}
static int storage_step(struct DiskRecoveryInfo* out) {
    u32 value=mmio_read32(g_operational,0x400+(g_storage_port-1)*16);
    if(g_storage_phase==SR_LIVE){*out=g_storage_original;return 1;}
    if(g_storage_phase==SR_CANDIDATE){*out=g_storage_candidate;return 1;}
    if(g_storage_phase==SR_REJECTED)return -1;
    if(g_storage_phase==SR_UNSAFE||g_command_timeout_epoch!=g_storage_command_epoch)return storage_unsafe();
    if(g_storage_phase==SR_RETIRE) {
        if(!xhci_disable_current_slot())return storage_unsafe();
        g_storage_phase=SR_DRAIN;return 0;
    }
    if(g_storage_phase==SR_DRAIN) {
        if(storage_drain_events())g_storage_phase=SR_WAIT;
        return 0;
    }
    if(g_storage_phase==SR_WAIT) {
        /* A late storage-port event must not park the HID event consumer at
           the head of the shared event ring while the drive remains absent. */
        if(!storage_drain_events())return 0;
        if(!(value&XHCI_PORT_CCS))return 0;
        if(vendor_port_owned(g_storage_port)||xhci_hid_claimed_port(g_storage_port))return storage_unsafe();
        u32 offset=0x400+(g_storage_port-1)*16;
        /* QEMU handles reset-start before W1C: a combined write leaves the
           old CSC latched. Ack first, then preserve any NEW disconnect. */
        mmio_write32(g_operational,offset,(value&XHCI_PORT_POWER)|XHCI_PORT_CHANGE_BITS);
        value=mmio_read32(g_operational,offset);
        if(!(value&XHCI_PORT_CCS)||(value&(1U<<17))){storage_io_failed();return 0;}
        reset_device_rings();
        g_storage_reset_bit=((value>>10)&15)>=4?XHCI_PORT_WARM_RESET:XHCI_PORT_RESET;
        mmio_write32(g_operational,offset,(value&XHCI_PORT_POWER)|g_storage_reset_bit);
        g_storage_guard=0;g_storage_phase=SR_RESET_WAIT;return 0;
    }
    if(!(value&XHCI_PORT_CCS)||(value&(1U<<17))) {storage_io_failed();return 0;}
    if(g_storage_phase==SR_RESET_WAIT) {
        if(++g_storage_guard>500)return storage_reject("USB recovery port reset timed out");
        if((value&g_storage_reset_bit)||!(value&XHCI_PORT_PED))return 0;
        g_port_id=g_storage_port;g_device_speed=(value>>10)&15;
        if(!g_device_speed||g_device_speed==2)return storage_reject("Unsupported USB storage speed");
        mmio_write32(g_operational,0x400+(g_storage_port-1)*16,(value&XHCI_PORT_POWER)|XHCI_PORT_CHANGE_BITS);
        g_storage_phase=SR_SETTLE;return 0;
    }
    if(!(value&XHCI_PORT_PED)){storage_io_failed();return 0;}
    switch(g_storage_phase) {
    case SR_SETTLE:delay_ms(20);g_storage_phase=SR_ADDRESS;break;
    case SR_ADDRESS:
        if(!xhci_address_device())goto failed;
        g_storage_phase=SR_HEAD;break;
    case SR_HEAD:
        if(!usb_get_descriptor(USB_DESC_DEVICE,0,g_device_descriptor,(u16)g_storage_probe_length))goto failed;
        if(g_control_actual<8||g_device_descriptor[0]<8||g_device_descriptor[1]!=1)
            return storage_reject("Invalid recovery device descriptor");
        g_storage_new_mps=g_device_speed>=4?(g_device_descriptor[7]==9?512:0):g_device_descriptor[7];
        if(g_storage_new_mps!=8&&g_storage_new_mps!=16&&g_storage_new_mps!=32&&g_storage_new_mps!=64&&g_storage_new_mps!=512)
            return storage_reject("Invalid recovery endpoint size");
        g_storage_phase=SR_MPS;break;
    case SR_MPS:
        if(!xhci_update_ep0_mps(g_storage_new_mps))goto failed;
        g_storage_phase=SR_DEVICE;break;
    case SR_DEVICE:
        if(!usb_get_descriptor(USB_DESC_DEVICE,0,g_device_descriptor,18))goto failed;
        if(g_control_actual!=18||g_device_descriptor[0]!=18||g_device_descriptor[1]!=1)
            return storage_reject("Invalid recovery device descriptor");
        storage_info_base(&g_storage_candidate);
        if(!g_device_descriptor[16]||!g_storage_original.identity[1])
            return storage_reject("USB reconnect needs an original complete serial");
        g_storage_phase=SR_LANG;break;
    case SR_LANG:
        if(!storage_string(0,0))goto failed;
        if(!storage_language())return storage_reject("USB serial language unavailable");
        g_storage_phase=SR_SERIAL;break;
    case SR_SERIAL:
        if(!storage_string(g_device_descriptor[16],g_storage_language))goto failed;
        if(!storage_serial(&g_storage_candidate))return storage_reject("USB serial unsupported; recovery blocked");
        g_storage_phase=SR_CONFIG_HEAD;break;
    case SR_CONFIG_HEAD:
        if(!usb_get_descriptor(USB_DESC_CONFIGURATION,0,g_config_descriptor,9))goto failed;
        if(g_control_actual!=9||g_config_descriptor[0]!=9||g_config_descriptor[1]!=2)
            return storage_reject("Invalid recovery configuration");
        g_storage_config_length=g_config_descriptor[2]|((u32)g_config_descriptor[3]<<8);
        if(g_storage_config_length<9||g_storage_config_length>sizeof(g_config_descriptor))
            return storage_reject("Recovery configuration too large");
        g_storage_phase=SR_CONFIG;break;
    case SR_CONFIG:
        if(!usb_get_descriptor(USB_DESC_CONFIGURATION,0,g_config_descriptor,(u16)g_storage_config_length))goto failed;
        if(g_control_actual!=g_storage_config_length||!parse_mass_storage_endpoints(g_storage_config_length))
            return storage_reject("No supported recovery BOT interface");
        g_storage_phase=SR_ENDPOINTS;break;
    case SR_ENDPOINTS:
        if(!xhci_configure_mass_storage())goto failed;
        g_storage_phase=SR_SET_CONFIG;break;
    case SR_SET_CONFIG:
        if(!usb_set_configuration(g_config_descriptor[5]))goto failed;
        g_storage_guard=0;g_storage_phase=SR_TUR;break;
    case SR_TUR: {
        u8 command[6]={0};
        if(!msc_command(command,6,0,0,1)) {
            if(g_storage_dma_blocked)goto failed;
            if(++g_storage_guard>=10)return storage_reject("USB recovery medium not ready");
        } else g_storage_phase=SR_CAPACITY;
        break;
    }
    case SR_CAPACITY: {
        u8 command[10]={SCSI_READ_CAPACITY_10};
        if(!msc_command(command,10,g_scsi_buffer,8,1))goto failed;
        u32 last=read_be32(g_scsi_buffer);
        if(last==0xffffffffU||read_be32(g_scsi_buffer+4)!=512)
            return storage_reject("Unsupported recovery capacity/sector size");
        g_sector_count=last+1;g_storage_candidate.media.sectors=g_sector_count;
        for(u32 i=0;i<4;i++)g_storage_candidate.identity[8+i]=(u8)(g_sector_count>>(i*8));
        g_storage_phase=SR_CANDIDATE;*out=g_storage_candidate;return 1;
    }
    default:return storage_unsafe();
    }
    return 0;
failed:
    if(g_command_timeout_epoch!=g_storage_command_epoch)return storage_unsafe();
    storage_io_failed();return 0;
}
static int storage_probe(u32 location,struct DiskRecoveryInfo* out) {
    if(!out||location||storage_present(location)<0)return -1;
    if(g_sync_active||xhci_hid_busy())return 0;
    g_recovery_wait_ms=100;
    int result=storage_step(out);
    g_recovery_wait_ms=0;return result;
}
static int storage_read(u32 location,u32 lba,void* out) {
    if(!out||location||storage_present(location)!=1||
       g_storage_phase!=SR_CANDIDATE||lba>=g_sector_count||g_sync_active||xhci_hid_busy())return 0;
    g_recovery_wait_ms=100;
    int ok=msc_read_sector_raw(lba,g_scsi_buffer);
    g_recovery_wait_ms=0;
    if(!ok){storage_io_failed();return 0;}
    if(storage_present(location)!=1)return 0;
    memory_copy(out,g_scsi_buffer,512);return 1;
}
static int storage_commit(u32 location) {
    if(location||storage_present(location)!=1||g_storage_phase!=SR_CANDIDATE||
       g_storage_dma_blocked||g_sync_active||!g_storage_original.identity[1]||
       g_storage_original.identity_size!=g_storage_candidate.identity_size||
       g_storage_original.media.sectors!=g_storage_candidate.media.sectors)return 0;
    for(u32 i=0;i<g_storage_original.identity_size;i++)
        if(g_storage_original.identity[i]!=g_storage_candidate.identity[i])return 0;
    g_storage_phase=SR_LIVE;g_status=USB_HOST_STATUS_MASS_STORAGE;g_error_stage="ready";return 1;
}
const struct DiskRecoveryOps* host_disk_recovery(void) {
    static const struct DiskRecoveryOps ops={DISK_RECOVERY_ABI,sizeof(struct DiskRecoveryOps),
        storage_present,storage_probe,storage_read,storage_commit};
    return &ops;
}
#endif
