/* Freestanding i386 tests of production xHCI rings and shared event dispatch. */
#define memcpy xhci_test_memcpy
#define memset xhci_test_memset
#include "../src/files/SDOS/DRIVERS/USB/XHCI.LIB/xhci.c"
#undef memcpy
#undef memset
static u8 runtime[128] __attribute__((aligned(64)));
static u8 operational[4096] __attribute__((aligned(64)));
static u32 doorbells[256];
static void finish(int status,const char* text) {
    unsigned length=0;while(text[length])length++;
    __asm__ volatile("int $0x80"::"a"(4),"b"(1),"c"(text),"d"(length):"memory");
    __asm__ volatile("int $0x80"::"a"(1),"b"(status):"memory");
    __builtin_unreachable();
}
#define CHECK(x) do {if(!(x))finish(1,"FAIL: " #x "\n");}while(0)
static const u8 receiver[]={
    0x05,1,0x09,2,0xa1,1,0x85,2,0x05,9,0x19,1,0x29,8,
    0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,0x05,1,0x09,0x30,0x09,0x31,
    0x16,0,0xf8,0x26,0xff,7,0x75,12,0x95,2,0x81,6,0xc0
};
static void prepare(void) {
    memory_set(g_hid_devices,0,sizeof(g_hid_devices));
    memory_set(g_hid_endpoints,0,sizeof(g_hid_endpoints));
    memory_set(g_event_trbs,0,sizeof(g_event_trbs));
    memory_set(runtime,0,sizeof(runtime));memory_set(operational,0,sizeof(operational));
    memory_set(doorbells,0,sizeof(doorbells));
    memory_set(g_hid_seen,0,sizeof(g_hid_seen));
    g_runtime=runtime;g_operational=operational;g_doorbells=doorbells;
    g_event_dequeue=0;g_event_cycle=1;g_sync_active=0;g_hid_inside=0;
    g_hid_read=g_hid_write=0;g_hid_started=g_controller_ready=1;
    g_hid_quarantined=0;g_hid_scan_port=1;g_hid_seen[1]=1;
    g_hid_clock=g_hid_frame=0;g_hid_scan_due=250000;g_max_ports=4;
    g_hid_storage_port=2;g_slot_id=1;g_port_id=2;
    g_status=USB_HOST_STATUS_MASS_STORAGE;
    g_hid_devices[0].used=1;g_hid_devices[0].slot=3;g_hid_devices[0].port=1;
    *(u32*)(operational+0x400)=XHCI_PORT_CCS|XHCI_PORT_PED;
    struct XhciHidEndpoint* e=&g_hid_endpoints[0];
    e->used=1;e->device=0;e->dci=3;e->mps=8;e->kind=USB_HID_MOUSE_RELATIVE;
    CHECK(hid_mouse_parse(&e->mouse,receiver,sizeof(receiver))==1);
    ring_init(&e->ring,e->trbs,XHCI_HID_TRBS);
    ring_init(&g_ep0_ring,g_ep0_trbs,XHCI_RING_TRBS);
    ring_init(&g_command_ring,g_command_trbs,XHCI_RING_TRBS);
    hid_arm(e);
}
static void event(unsigned index,u32 pointer,unsigned slot,unsigned dci,unsigned code,unsigned residual) {
    g_event_trbs[index]=(struct XhciTrb){pointer,0,(code<<24)|residual,
        (slot<<24)|(dci<<16)|(TRB_TYPE_TRANSFER_EVENT<<10)|1};
}
static void mouse_data(void) {
    const u8 data[]={2,0x19,0xff,7,0x80};
    memory_copy(g_hid_endpoints[0].buffer,data,sizeof(data));
}
static void decode_and_dispatch(void) {
    prepare();mouse_data();
    event(0,g_hid_endpoints[0].pending,3,3,13,3);
    struct UsbHidReport report;
    CHECK(usb_hid_host()->version==USB_HID_HOST_VERSION);
    CHECK(!usb_hid_host()->init(0)); /* Idempotent, no port reset or storage mutation. */
    CHECK(g_slot_id==1 && g_port_id==2 && g_status==USB_HOST_STATUS_MASS_STORAGE);
    CHECK(hid_host_next(&report)==1 && report.kind==USB_HID_MOUSE_RELATIVE && report.length==9);
    CHECK(report.data[0]==0x19 && report.data[1]==255 && report.data[2]==7);
    CHECK(report.data[5]==0 && report.data[6]==0xf8 && report.data[7]==255 && report.data[8]==255);
    CHECK(g_hid_endpoints[0].active && doorbells[3]==3);
    CHECK(g_slot_id==1 && g_ep0_ring.enqueue==0);

    prepare();mouse_data();
    event(0,g_hid_endpoints[0].pending,3,3,13,3);
    event(1,phys32(&g_ep0_trbs[2]),1,1,1,0);
    CHECK(usb_get_descriptor(1,0,g_device_descriptor,8));
    CHECK(g_control_actual==8 && g_event_dequeue==2 && g_hid_write==1);
    CHECK(hid_host_next(&report)==1 && report.data[0]==0x19);

    prepare();mouse_data();
    event(0,g_hid_endpoints[0].pending,3,3,13,3);
    g_event_trbs[1]=(struct XhciTrb){phys32(g_command_trbs),0,1U<<24,
        (TRB_TYPE_COMMAND_COMPLETION<<10)|1};
    CHECK(wait_command(phys32(g_command_trbs),0));
    CHECK(g_hid_write==1 && g_event_dequeue==2);

    prepare();mouse_data();
    g_bulk_in_dci=5;
    ring_init(&g_bulk_in_ring,g_bulk_in_trbs,XHCI_RING_TRBS);
    event(0,g_hid_endpoints[0].pending,3,3,13,3);
    event(1,phys32(g_bulk_in_trbs),1,5,1,0);
    u32 actual=0;
    CHECK(xhci_bulk_transfer(&g_bulk_in_ring,5,g_scsi_buffer,512,1,&actual));
    CHECK(actual==512 && g_hid_write==1 && g_event_dequeue==2);

    prepare();
    event(0,phys32(g_ep0_trbs),1,1,1,0);
    g_sync_active=1;
    CHECK(!hid_host_next(&report) && g_event_dequeue==0);
    g_sync_active=0;
    CHECK(wait_transfer(1,1,8,phys32(g_ep0_trbs),0,phys32(g_ep0_trbs),&actual));
    CHECK(actual==8 && g_event_dequeue==1);
}
static void packet_guards(void) {
    prepare();mouse_data();struct XhciHidEndpoint* e=&g_hid_endpoints[0];
    struct XhciTrb ev={e->pending+16,0,(13U<<24)|3,(3U<<24)|(3U<<16)|(32U<<10)|1};
    CHECK(xhci_hid_event(&ev) && e->active && !g_hid_write);
    ev.parameter_low=e->pending;ev.parameter_high=1;
    CHECK(xhci_hid_event(&ev) && e->active);
    ev.parameter_high=0;ev.control|=4;
    CHECK(xhci_hid_event(&ev) && e->active);
    ev.control&=~4U;e->buffer[0]=99;
    CHECK(xhci_hid_event(&ev) && e->active && !g_hid_write);
    ev.parameter_low=e->pending;e->buffer[0]=2;ev.status=(13U<<24)|4;
    CHECK(xhci_hid_event(&ev) && e->active && !g_hid_write);
    ev.parameter_low=e->pending;ev.status=(13U<<24)|9;
    CHECK(xhci_hid_event(&ev) && !e->active && e->failed);
    prepare();e=&g_hid_endpoints[0];e->kind=USB_HID_KEYBOARD;
    memory_set(e->buffer,0,8);e->buffer[2]=4;
    event(0,e->pending,3,3,1,0);
    struct UsbHidReport r;CHECK(hid_host_next(&r)==1 && r.kind==USB_HID_KEYBOARD && r.data[2]==4);
}
static void wrap_and_queue(void) {
    prepare();struct XhciHidEndpoint* e=&g_hid_endpoints[0];
    for (unsigned i=0;i<100;i++) {
        mouse_data();
        struct XhciTrb ev={e->pending,0,(13U<<24)|3,(3U<<24)|(3U<<16)|(32U<<10)|1};
        CHECK(xhci_hid_event(&ev));
        CHECK(e->active && e->ring.enqueue<XHCI_HID_TRBS-1);
    }
    CHECK(g_hid_write-g_hid_read==XHCI_HID_QUEUE);
    CHECK(e->ring.cycle==1 && e->ring.enqueue==11);
    g_sync_active=1;struct UsbHidReport r;
    CHECK(!hid_host_next(&r));g_sync_active=0;
    for(unsigned i=0;i<XHCI_HID_QUEUE;i++)CHECK(hid_host_next(&r)==1);
    CHECK(!hid_host_next(&r));
    CHECK(hid_interval(1,10)==6 && hid_interval(2,1)==3);
    CHECK(hid_interval(3,1)==0 && hid_interval(3,16)==15 && hid_interval(3,17)==255);
    *(u32*)runtime=0x3fff;g_hid_frame=0x3ffe;
    CHECK(hid_clock_us()==125);*(u32*)runtime=0;CHECK(hid_clock_us()==250);
}
static void removal(void) {
    prepare();mouse_data();
    event(0,g_hid_endpoints[0].pending,3,3,13,3);
    CHECK(xhci_hid_event(&g_event_trbs[0]));
    g_event_trbs[0]=(struct XhciTrb){phys32(g_command_trbs),0,1U<<24,
        (TRB_TYPE_COMMAND_COMPLETION<<10)|1};
    *(u32*)(operational+0x400)=0;
    struct UsbHidReport report;
    CHECK(hid_host_next(&report)==1 && report.kind==USB_HID_REMOVED && report.id==0);
    CHECK(!g_hid_devices[0].used && !g_hid_endpoints[0].used && !g_dcbaa[3]);
    CHECK(!hid_host_next(&report));
    CHECK(g_slot_id==1 && g_status==USB_HOST_STATUS_MASS_STORAGE);

    prepare();
    g_event_trbs[0]=(struct XhciTrb){phys32(g_command_trbs),0,5U<<24,
        (TRB_TYPE_COMMAND_COMPLETION<<10)|1};
    *(u32*)(operational+0x400)=0;
    CHECK(hid_host_next(&report)==1 && report.kind==USB_HID_REMOVED);
    CHECK(g_hid_devices[0].used==2 && g_hid_devices[0].slot==3);
    CHECK(g_hid_endpoints[0].used==2 && !g_hid_endpoints[0].active);
    CHECK(g_hid_quarantined);
}
static void attachment_safety(void) {
    prepare();g_hid_started=0;g_controller_ready=0;
    /* Any accidental cold-init MMIO/PCI access fails this host test. */
    g_mmio=g_operational=g_runtime=0;g_doorbells=0;
    CHECK(usb_hid_host()->init(0)==-1 && !g_hid_started && !g_hid_inside);
    CHECK(g_slot_id==1 && g_port_id==2 && g_status==USB_HOST_STATUS_MASS_STORAGE);
    prepare();g_hid_started=0;
    CHECK(!usb_hid_host()->init(0) && g_hid_started);
    CHECK(g_hid_storage_port==2 && g_slot_id==1 && !g_command_ring.enqueue);
}
static void quarantine_safety(void) {
    prepare();
    g_event_trbs[0]=(struct XhciTrb){phys32(g_command_trbs),0,5U<<24,
        (TRB_TYPE_COMMAND_COMPLETION<<10)|1};
    hid_forget(0);
    CHECK(g_hid_quarantined && g_hid_devices[0].used==2);
    memory_set(g_hid_input,0xa5,sizeof(g_hid_input));
    memory_set(g_hid_transfer,0x5a,sizeof(g_hid_transfer));
    u32 commands=g_command_ring.enqueue;
    *(u32*)(operational+0x420)=XHCI_PORT_CCS|XHCI_PORT_PED|(1U<<10);
    hid_scan_port(3);
    CHECK(!hid_enumerate(0,3,1));
    u8 payload=0xff;
    CHECK(hid_control(&g_hid_devices[0],0x21,9,0,0,&payload,1)==-1);
    CHECK(g_command_ring.enqueue==commands && !g_hid_seen[3]);
    for(unsigned i=0;i<sizeof(g_hid_input);i++)CHECK(g_hid_input[i]==0xa5);
    for(unsigned i=0;i<sizeof(g_hid_transfer);i++)CHECK(g_hid_transfer[i]==0x5a);
#if XHCI_HID_DEVICES > 1
    /* Another device's existing interrupt ring continues after quarantine. */
    g_hid_devices[1].used=1;g_hid_devices[1].slot=4;g_hid_devices[1].port=3;
    struct XhciHidEndpoint* e=&g_hid_endpoints[1];
    e->used=1;e->device=1;e->dci=3;e->mps=8;e->kind=USB_HID_MOUSE;
    ring_init(&e->ring,e->trbs,XHCI_HID_TRBS);hid_arm(e);
    memory_copy(e->buffer,(u8[]){1,5,255},3);
    event(g_event_dequeue,e->pending,4,3,13,5);
    struct UsbHidReport r;
    CHECK(hid_host_next(&r)==1 && r.kind==USB_HID_REMOVED);
    CHECK(hid_host_next(&r)==1 && r.kind==USB_HID_MOUSE && r.id==1 && r.data[1]==5);
    CHECK(e->active && g_command_ring.enqueue==commands);
#endif
}
static void fast_reconnect(void) {
    prepare();mouse_data();
    struct XhciTrb old={g_hid_endpoints[0].pending,0,(13U<<24)|3,
        (3U<<24)|(3U<<16)|(32U<<10)|1};
    CHECK(xhci_hid_event(&old) && g_hid_write==1);
    /* CCS is already high again; CSC is the only evidence of replacement. */
    *(u32*)(operational+0x400)=XHCI_PORT_CCS|XHCI_PORT_PED|XHCI_PORT_POWER|
        XHCI_HID_PORT_CSC|(1U<<21)|(1U<<25);
    g_event_trbs[0]=(struct XhciTrb){phys32(g_command_trbs),0,1U<<24,
        (TRB_TYPE_COMMAND_COMPLETION<<10)|1};
    struct UsbHidReport r;
    CHECK(hid_host_next(&r)==1 && r.kind==USB_HID_REMOVED && !g_hid_seen[1]);
    CHECK(!g_hid_devices[0].used && !g_hid_endpoints[0].used);
    u32 written=*(u32*)(operational+0x400);
    CHECK((written&XHCI_PORT_CHANGE_BITS)==XHCI_HID_PORT_CSC);
    CHECK(!(written&(XHCI_PORT_PED|XHCI_PORT_RESET|XHCI_PORT_WARM_RESET|(1U<<16))));
    CHECK((written&(XHCI_PORT_POWER|(1U<<25)))==(XHCI_PORT_POWER|(1U<<25)));
    CHECK(!hid_host_next(&r)); /* Old queued input was invalidated. */

    prepare();mouse_data();
    CHECK(xhci_hid_event(&(struct XhciTrb){g_hid_endpoints[0].pending,0,(13U<<24)|3,
        (3U<<24)|(3U<<16)|(32U<<10)|1}));
    u32 storage_status=XHCI_PORT_CCS|XHCI_PORT_PED|XHCI_HID_PORT_CSC;
    *(u32*)(operational+0x410)=storage_status;
    g_event_trbs[0]=(struct XhciTrb){2U<<24,0,1U<<24,(34U<<10)|1};
    CHECK(hid_host_next(&r)==1 && r.kind==USB_HID_MOUSE_RELATIVE);
    CHECK(g_event_dequeue==0 && *(u32*)(operational+0x410)==storage_status);
    CHECK(!hid_host_next(&r) && g_event_dequeue==0 && !g_command_ring.enqueue);
    CHECK(!g_hid_endpoints[0].removed && g_hid_devices[0].used==1);
    /* The storage owner can still receive its port event and its completion. */
    struct XhciTrb storage_event;
    CHECK(next_event(&storage_event,1) && (storage_event.parameter_low>>24)==2);
    event(1,phys32(g_ep0_trbs),1,1,1,0);
    u32 actual=0;
    CHECK(wait_transfer(1,1,8,phys32(g_ep0_trbs),0,phys32(g_ep0_trbs),&actual));
    CHECK(actual==8 && g_event_dequeue==2);
}
#ifdef XHCI_HID_DEEP
/* What the controller does: the oldest request gets a report. */
static unsigned place;
static u32 complete(unsigned index,u8 b,int dx,int dy) {
    const u8 data[]={2,b,(u8)dx,(u8)(((u32)dx>>8&15)|((u32)dy&15)<<4),(u8)((u32)dy>>4)};
    memory_copy(g_hid_deep[0].buffer[index],data,sizeof(data));return phys32(&g_hid_deep[0].trbs[index]);
}
static void many_reports(void) {
    prepare();struct XhciHidEndpoint* e=&g_hid_endpoints[0];memory_set(&e->ring,0,sizeof(e->ring));e->active=0;
    e->deep=1;ring_init(&e->ring,g_hid_deep[0].trbs,XHCI_HID_DEEP_TRBS);hid_arm(e);place=0;
    CHECK(e->waiting==XHCI_HID_DEEP_WAITING && e->ring.enqueue==XHCI_HID_DEEP_WAITING);
    struct UsbHidReport r;int x=0,y=0,want_x=0,want_y=0;
    for(unsigned picture=0;picture<40;picture++) {
        unsigned n=picture%XHCI_HID_DEEP_WAITING+1;     /* so many reports between two pictures */
        for(unsigned i=0;i<n;i++) {
            int dx=(int)(i*7%61)-20,dy=(int)(picture+i)%19-9;want_x+=dx;want_y+=dy;
            unsigned at=(g_event_dequeue+i)%XHCI_EVENT_TRBS;
            event(at,complete(place,0,dx,dy),3,3,13,3);place=(place+1)%(XHCI_HID_DEEP_TRBS-1);
            if(at<g_event_dequeue)g_event_trbs[at].control^=1;
            if(!g_event_cycle)g_event_trbs[at].control^=1;
        }
        unsigned got=0;while(hid_host_next(&r)==1){CHECK(r.kind==USB_HID_MOUSE_RELATIVE && r.length==9);x+=hid_get32(r.data+1);y+=hid_get32(r.data+5);got++;}
        CHECK(got==1 && x==want_x && y==want_y && e->waiting==XHCI_HID_DEEP_WAITING && e->active);
    }
    /* A click is not joined with its release. */
    struct XhciTrb ev={0,0,(13U<<24)|3,(3U<<24)|(3U<<16)|(32U<<10)|1};
    for(unsigned i=0;i<6;i++){ev.parameter_low=complete(place,i/2==1,5,-1);CHECK(xhci_hid_event(&ev));place=(place+1)%(XHCI_HID_DEEP_TRBS-1);}
    for(unsigned i=0;i<3;i++)CHECK(hid_host_next(&r)==1 && r.data[0]==(i==1) && hid_get32(r.data+1)==10 && hid_get32(r.data+5)==-2);
    CHECK(!hid_host_next(&r));
    /* The same event again, one of no request, and one whose predecessor's got lost. */
    CHECK(xhci_hid_event(&ev) && !hid_host_next(&r) && e->waiting==XHCI_HID_DEEP_WAITING);
    ev.parameter_low+=4;CHECK(xhci_hid_event(&ev) && e->waiting==XHCI_HID_DEEP_WAITING);
    ev.parameter_low=phys32(&g_hid_deep[0].trbs[XHCI_HID_DEEP_TRBS-1]);CHECK(xhci_hid_event(&ev) && e->waiting==XHCI_HID_DEEP_WAITING);
    place=(place+1)%(XHCI_HID_DEEP_TRBS-1);ev.parameter_low=complete(place,0,3,4);
    CHECK(xhci_hid_event(&ev) && hid_host_next(&r)==1 && hid_get32(r.data+1)==3 && e->waiting==XHCI_HID_DEEP_WAITING);
    place=(place+1)%(XHCI_HID_DEEP_TRBS-1);
    /* The boot protocol: signed bytes. */
    e->kind=USB_HID_MOUSE;memory_copy(g_hid_deep[0].buffer[place],(u8[]){1,250,7},3);ev.parameter_low=phys32(&g_hid_deep[0].trbs[place]);ev.status=(13U<<24)|5;
    CHECK(xhci_hid_event(&ev) && hid_host_next(&r)==1 && r.kind==USB_HID_MOUSE_RELATIVE && r.data[0]==1 && hid_get32(r.data+1)==-6 && hid_get32(r.data+5)==7);
    place=(place+1)%(XHCI_HID_DEEP_TRBS-1);ev.parameter_low=phys32(&g_hid_deep[0].trbs[place]);ev.status=4U<<24;
    CHECK(xhci_hid_event(&ev) && !e->active && e->failed);
}
#else
static void many_reports(void) {}
#endif
void _start(void) {
    many_reports();decode_and_dispatch();packet_guards();wrap_and_queue();removal();
    attachment_safety();quarantine_safety();fast_reconnect();
    finish(0,"PASS: xHCI HID rings, storage event ownership, attach-only init, scratch quarantine, fast reconnect, receiver reports and removal\n");
}
