#include "battery.h"
static char report[4096];static usize used;
static void text(const char* s){while(*s && used+1<sizeof(report))report[used++]=*s++;report[used]=0;}
static void number(u32 n){if(n==BATTERY_UNKNOWN){text("unknown");return;}char b[11];u32 i=10;b[i]=0;do{b[--i]='0'+n%10;n/=10;}while(n);text(b+i);}
static void field(const char* label,u32 n){text(label);number(n);text("\n");}
static int equal(const char* a,const char* b){while(*a&&*b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}return *a==*b;}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line?api->get_command_line():"";char output[256]={0};u32 index=0;used=0;
    while(*args) {
        while(*args==' ')args++;if(!*args)break;
        char token[32];usize n=0;while(*args && *args!=' ' && n+1<sizeof(token))token[n++]=*args++;token[n]=0;
        if(equal(token,"INFO"))continue;
        if(equal(token,"-O")){while(*args==' ')args++;n=0;while(*args && n+1<sizeof(output))output[n++]=*args++;output[n]=0;if(*args || !n){api->print("BATTERY: invalid output path.\n");return;}break;}
        if(token[0]>='0' && token[0]<='9' && !token[1]){index=(u32)(token[0]-'0');continue;}
        api->print("BATTERY [INFO] [0-9] [-o /battery.txt]\nReads ACPI battery percentage, charging, capacity, voltage and identity.\n");return;
    }
    if(!api->lib_open || !api->lib_get_export || !api->lib_close){api->print("Battery library API unavailable.\n");return;}
    int handle=api->lib_open("/SDOS/LIBS/BATTERY.LIB");
    if(handle<=0){api->print("Cannot load /SDOS/LIBS/BATTERY.LIB\n");return;}
    battery_api_fn version=(battery_api_fn)api->lib_get_export(handle,"battery_api");
    battery_read_fn read=(battery_read_fn)api->lib_get_export(handle,"battery_read");
    if(!version || version()!=BATTERY_ABI || !read){api->print("Incompatible battery library.\n");api->lib_close(handle);return;}
    api->print("Reading ACPI battery information...\n");
    struct BatteryInfo info={0};int result=read(api,index,&info,sizeof(info));
    text("SDOS BATTERY\n");text(info.stage);text("\n");field("Battery count: ",info.count);field("Index: ",index);
    text("Path: ");text(info.path);text("\nPresent: ");text(info.present?"yes":"no");
    text("\nAC adapter: ");text(info.ac_online==BATTERY_UNKNOWN?"unknown":info.ac_online?"online":"offline");
    text("\nCharge: ");number(info.percentage);if(info.percentage!=BATTERY_UNKNOWN)text("%");
    text("\nState: ");
    if(info.state==BATTERY_UNKNOWN)text("unknown");else {
        if(info.state&1)text("discharging ");if(info.state&2)text("charging ");if(info.state&4)text("critical ");if(!(info.state&7))text("idle / not charging");
    }
    text("\nCapacity/rate units: ");text(info.power_unit==0?"mWh / mW":info.power_unit==1?"mAh / mA":"unknown");text("\n");
    field("Design capacity: ",info.design_capacity);field("Last full capacity: ",info.full_capacity);
    field("Remaining capacity: ",info.remaining);field("Present rate: ",info.rate);
    field("Voltage (mV): ",info.voltage);field("Design voltage (mV): ",info.design_voltage);field("Cycle count: ",info.cycles);
    text("Model: ");text(info.model);text("\nSerial: ");text(info.serial);text("\nChemistry: ");text(info.chemistry);text("\nManufacturer: ");text(info.manufacturer);text("\n");
    field("Embedded controllers: ",info.ec_count);field("ACPI method error: ",info.method_error);
    text("Result: ");if(result<0){text("-");number(0U-(u32)result);}else number((u32)result);
    text("\nDiagnostic: ");text(info.diagnostic);text("\nNo charge thresholds or power policy changed.\n");
    api->lib_close(handle);api->print(report);
    if(*output)api->print(api->fs_write_file && !api->fs_write_file(output,report,used)?"Battery report saved.\n":"Could not save battery report.\n");
}
