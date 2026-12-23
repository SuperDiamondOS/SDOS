#include "platform.h"
#include <uacpi/opregion.h>
#include <uacpi/resources.h>
#include <uacpi/utilities.h>

struct EmbeddedController {u16 data,command;u32 ports;int global_lock;};
static struct EmbeddedController controllers[4];
static u32 ec_count, wanted;
static struct BatteryInfo* current;
static volatile u32 busy;

u32 battery_api(void){return BATTERY_ABI;}
static int ec_wait(struct EmbeddedController* ec,u8 mask,u8 value) {
    uacpi_u64 end=uacpi_kernel_get_nanoseconds_since_boot()+100000000ULL;
    do {if((battery_in8(ec->command)&mask)==value)return 1;uacpi_kernel_stall(10);}while(uacpi_kernel_get_nanoseconds_since_boot()<end);
    return 0;
}
static uacpi_status ec_region(uacpi_region_op op,uacpi_handle data) {
    if(op==UACPI_REGION_OP_ATTACH) {
        uacpi_region_attach_data* a=data;
        if(a->generic_info.base>255 || a->generic_info.length>256-a->generic_info.base)return UACPI_STATUS_INVALID_ARGUMENT;
        a->out_region_context=a->handler_context;return UACPI_STATUS_OK;
    }
    if(op==UACPI_REGION_OP_DETACH)return UACPI_STATUS_OK;
    if(op!=UACPI_REGION_OP_READ && op!=UACPI_REGION_OP_WRITE)return UACPI_STATUS_UNIMPLEMENTED;
    uacpi_region_rw_data* rw=data;
    struct EmbeddedController* ec=rw->region_context;
    if(!ec || ec->ports!=2 || !rw->byte_width || rw->byte_width>8 || rw->address>256U-rw->byte_width)return UACPI_STATUS_INVALID_ARGUMENT;
    /* Do not race SMM on machines which explicitly require the ACPI global
       lock. This polled implementation cannot service its SCI handshake. */
    if(ec->global_lock)return UACPI_STATUS_UNIMPLEMENTED;
    uacpi_u64 value=rw->value;
    if(op==UACPI_REGION_OP_READ)rw->value=0;
    for(u32 i=0;i<rw->byte_width;i++) {
        if(!ec_wait(ec,3,0))return UACPI_STATUS_HARDWARE_TIMEOUT;
        battery_out8(ec->command,op==UACPI_REGION_OP_READ?0x80:0x81);
        if(!ec_wait(ec,2,0))return UACPI_STATUS_HARDWARE_TIMEOUT;
        battery_out8(ec->data,(u8)(rw->address+i));
        if(op==UACPI_REGION_OP_READ) {
            if(!ec_wait(ec,1,1))return UACPI_STATUS_HARDWARE_TIMEOUT;
            rw->value|=(uacpi_u64)battery_in8(ec->data)<<(i*8);
        } else {
            if(!ec_wait(ec,2,0))return UACPI_STATUS_HARDWARE_TIMEOUT;
            battery_out8(ec->data,(u8)(value>>(i*8)));
            if(!ec_wait(ec,2,0))return UACPI_STATUS_HARDWARE_TIMEOUT;
        }
    }
    return UACPI_STATUS_OK;
}
static uacpi_iteration_decision ec_resource(void* user,uacpi_resource* r) {
    struct EmbeddedController* ec=user;u16 port=0;
    if(r->type==UACPI_RESOURCE_TYPE_IO && r->io.length==1 && r->io.minimum==r->io.maximum)port=r->io.minimum;
    if(r->type==UACPI_RESOURCE_TYPE_FIXED_IO && r->fixed_io.length==1)port=r->fixed_io.address;
    if(port && ec->ports<2){if(!ec->ports)ec->data=port;else ec->command=port;ec->ports++;}
    return UACPI_ITERATION_DECISION_CONTINUE;
}
static uacpi_iteration_decision find_ec(void* user,uacpi_namespace_node* node,uacpi_u32 depth) {
    (void)user;(void)depth;
    if(ec_count==4)return UACPI_ITERATION_DECISION_CONTINUE;
    struct EmbeddedController* ec=&controllers[ec_count];*ec=(struct EmbeddedController){0};
    uacpi_u64 glk=0;uacpi_status status=uacpi_eval_simple_integer(node,"_GLK",&glk);
    if(status!=UACPI_STATUS_OK && status!=UACPI_STATUS_NOT_FOUND)return UACPI_ITERATION_DECISION_CONTINUE;
    ec->global_lock=glk!=0;
    status=uacpi_for_each_device_resource(node,"_CRS",ec_resource,ec);
    if(status || ec->ports!=2)return UACPI_ITERATION_DECISION_CONTINUE;
    status=uacpi_install_address_space_handler(node,UACPI_ADDRESS_SPACE_EMBEDDED_CONTROLLER,ec_region,ec);
    if(!status) {
        ec_count++;
        (void)uacpi_reg_all_opregions(node,UACPI_ADDRESS_SPACE_EMBEDDED_CONTROLLER);
        if(glk)battery_copy(battery_log,sizeof(battery_log),"EC requires ACPI global-lock/SCI support; this polled backend refuses unsynchronized access.");
    }
    return UACPI_ITERATION_DECISION_CONTINUE;
}

void battery_connect_ec(void){ec_count=0;(void)uacpi_find_devices("PNP0C09",find_ec,0);}

static u32 integer(const uacpi_object_array* a,u32 at) {
    uacpi_u64 n;if(at>=a->count || uacpi_object_get_integer(a->objects[at],&n) || n>0xffffffffULL)return BATTERY_UNKNOWN;
    return (u32)n;
}
static void string(const uacpi_object_array* a,u32 at,char* out,usize cap) {
    uacpi_data_view v;if(at>=a->count || uacpi_object_get_string(a->objects[at],&v))return;
    usize n=v.length;if(n>=cap)n=cap-1;
    for(usize i=0;i<n;i++)out[i]=v.text[i];
    out[n]=0;
}
static int package(uacpi_namespace_node* node,const char* name,uacpi_object** obj,uacpi_object_array* arr) {
    uacpi_status rc=uacpi_eval_simple_package(node,name,obj);
    if(!rc)rc=uacpi_object_get_package(*obj,arr);
    return (int)rc;
}
static uacpi_iteration_decision find_ac(void* user,uacpi_namespace_node* node,uacpi_u32 depth) {
    (void)user;(void)depth;uacpi_u64 value;
    if(!uacpi_eval_simple_integer(node,"_PSR",&value) && value<=1) {
        if(current->ac_online==BATTERY_UNKNOWN)current->ac_online=0;
        current->ac_online|=(u32)value;
    }
    return UACPI_ITERATION_DECISION_CONTINUE;
}
static uacpi_iteration_decision find_battery(void* user,uacpi_namespace_node* node,uacpi_u32 depth) {
    (void)user;(void)depth;
    if(current->count++!=wanted)return UACPI_ITERATION_DECISION_CONTINUE;
    const char* path=uacpi_namespace_node_generate_absolute_path(node);
    battery_copy(current->path,sizeof(current->path),path);uacpi_free_absolute_path(path);
    uacpi_u64 sta=0x1f;uacpi_status status=uacpi_eval_simple_integer(node,"_STA",&sta);
    if(status && status!=UACPI_STATUS_NOT_FOUND){current->method_error=status;return UACPI_ITERATION_DECISION_CONTINUE;}
    current->present=(sta&0x10)!=0;
    if(!current->present){battery_copy(current->stage,sizeof(current->stage),"Battery bay is empty.");return UACPI_ITERATION_DECISION_CONTINUE;}
    uacpi_object* obj=0;uacpi_object_array a;u32 shift=1;
    int rc=package(node,"_BIX",&obj,&a);
    if(rc) {if(obj)uacpi_object_unref(obj);obj=0;shift=0;rc=package(node,"_BIF",&obj,&a);}
    if(!rc && a.count>=(shift?20U:13U)) {
        current->power_unit=integer(&a,shift);
        current->design_capacity=integer(&a,1+shift);
        current->full_capacity=integer(&a,2+shift);
        current->design_voltage=integer(&a,4+shift);
        current->cycles=shift?integer(&a,8):BATTERY_UNKNOWN;
        u32 strings=shift?16:9;
        string(&a,strings,current->model,sizeof(current->model));
        string(&a,strings+1,current->serial,sizeof(current->serial));
        string(&a,strings+2,current->chemistry,sizeof(current->chemistry));
        string(&a,strings+3,current->manufacturer,sizeof(current->manufacturer));
    } else current->method_error=rc?rc:UACPI_STATUS_TYPE_MISMATCH;
    if(obj)uacpi_object_unref(obj);
    obj=0;
    rc=package(node,"_BST",&obj,&a);
    if(!rc && a.count>=4) {
        current->state=integer(&a,0);current->rate=integer(&a,1);
        current->remaining=integer(&a,2);current->voltage=integer(&a,3);
        if(current->power_unit<=1 && current->remaining!=BATTERY_UNKNOWN &&
           current->full_capacity!=BATTERY_UNKNOWN && current->full_capacity) {
            uacpi_u64 percentage=(uacpi_u64)current->remaining*100/current->full_capacity;
            current->percentage=percentage>100?100:(u32)percentage;
        }
    } else current->method_error=rc?rc:UACPI_STATUS_TYPE_MISMATCH;
    if(obj)uacpi_object_unref(obj);
    battery_copy(current->stage,sizeof(current->stage),current->method_error?
        "Battery found, but one or more firmware methods failed; unknown fields are not guessed.":"ACPI battery status read successfully.");
    return UACPI_ITERATION_DECISION_CONTINUE;
}

int battery_read(const struct KernelApi* api,u32 index,struct BatteryInfo* info,usize size) {
    if(!api || !info || size<sizeof(*info) || !api->mem_alloc || !api->mem_free)return -1;
    if(!__sync_bool_compare_and_swap(&busy,0,1))return -2;
    *info=(struct BatteryInfo){.size=sizeof(*info),.index=index,
        .ac_online=BATTERY_UNKNOWN,.percentage=BATTERY_UNKNOWN,.state=BATTERY_UNKNOWN,
        .power_unit=BATTERY_UNKNOWN,.design_capacity=BATTERY_UNKNOWN,.full_capacity=BATTERY_UNKNOWN,
        .remaining=BATTERY_UNKNOWN,.rate=BATTERY_UNKNOWN,.voltage=BATTERY_UNKNOWN,
        .design_voltage=BATTERY_UNKNOWN,.cycles=BATTERY_UNKNOWN};
    current=info;wanted=index;ec_count=0;int result=-3;
    if(!battery_platform_init(api))goto finish;
    uacpi_status status=uacpi_initialize(UACPI_FLAG_NO_ACPI_MODE|UACPI_FLAG_BAD_CSUM_FATAL);
    if(status){info->method_error=status;battery_copy(info->stage,sizeof(info->stage),"ACPI tables unavailable or invalid.");goto reset;}
    status=uacpi_namespace_load();
    if(status){info->method_error=status;battery_copy(info->stage,sizeof(info->stage),"ACPI namespace load failed.");goto reset;}
    /* No global namespace initialization: avoid running unrelated GPU, USB,
       power, or sleep methods while obtaining a battery snapshot. */
    battery_connect_ec();
    info->ec_count=ec_count;
    (void)uacpi_find_devices("ACPI0003",find_ac,0);
    status=uacpi_find_devices("PNP0C0A",find_battery,0);
    if(status)info->method_error=status;
    if(index>=info->count) {battery_copy(info->stage,sizeof(info->stage),"No battery at this index (normal on a desktop/VM).");result=1;}
    else result=info->method_error?-4:0;
reset:
    uacpi_state_reset();
finish:
    battery_copy(info->diagnostic,sizeof(info->diagnostic),battery_log);
    current=0;__sync_lock_release(&busy);return result;
}
