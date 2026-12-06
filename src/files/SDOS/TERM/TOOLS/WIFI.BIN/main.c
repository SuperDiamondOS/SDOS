#include "wifi_driver.h"
#include "management.h"
#include "radio.h"
#include "selection.h"
#include "hotspot_parse.h"
static char report[32768];
static usize used;
static void text(const char* s){while(*s && used+1<sizeof(report))report[used++]=*s++;report[used]=0;}
static void hex(u32 n){char b[11]="0x00000000";const char* d="0123456789ABCDEF";for(u32 i=0;i<8;i++)b[9-i]=d[(n>>(i*4))&15];text(b);}
static void number(u32 n){char b[11];u32 i=10;b[i]=0;do{b[--i]=(char)('0'+n%10);n/=10;}while(n);text(b+i);}
static void field(const char* name,u32 value){text(name);hex(value);text("\n");}
static int equal(const char* a,const char* b){while(*a&&*b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}return *a==*b;}
static int join(char* out,usize capacity,const char* dir,const char* name) {
    usize n=0;while(*dir){if(n+1>=capacity)return 0;out[n++]=*dir++;}
    while(*name){if(n+1>=capacity)return 0;out[n++]=*name++;}out[n]=0;return 1;
}
static void mac_address(const u8* mac) {
    const char* digits="0123456789ABCDEF";
    for(u32 i=0;i<6;i++){char s[3]={digits[mac[i]>>4],digits[mac[i]&15],0};if(i)text(":");text(s);}
}
static const char hotspot_usage[]=
    "WIFI HOTSPOT ENABLE \"SSID\" [\"PASSWORD\"] [-o /report.txt]\n"
    "WIFI HOTSPOT DISABLE | STATUS [-o /report.txt]\n"
    "WIFI HOTSPOT SETPASSWD \"PASSWORD\" [-o /report.txt]\n"
    "WIFI HOTSPOT OTP [seconds] [-o /report.txt] (default 300; range 1..86400)\n"
    "WIFI HOTSPOT MODE OTP|PASSWORD|OPEN [-o /report.txt]\n"
    "SSID: 1..32 bytes. WPA2 password: 8..63 printable ASCII or 64 hex digits.\n"
    "Omitted ENABLE password selects OPEN: no encryption.\n"
    "PASSWORD needs a configured password and accepts it plus an available single-use OTP.\n"
    "OTP mode accepts only the single-use OTP; generating one does not change mode.\n"
    "OPEN has no encryption. OTP credentials are displayed only by OTP, never saved by -o.\n"
    "AP PHY capability: up to 65000 kbps HT20 or 54000 kbps legacy, not measured throughput.\n"
    "64 client slots; concurrent hardware load is unvalidated. No same-radio STA+AP.\n"
    "BCM4313 is 2.4 GHz b/g/n, not Wi-Fi 7 or 6 GHz. AP rates/load require hardware validation.\n";
static const char* hotspot_error(int rc) {
    switch(rc) {
    case WIFI_HOTSPOT_INVALID:return "Invalid hotspot request or unsupported configuration.";
    case WIFI_HOTSPOT_BUSY:case -2:return "Same-radio busy: disconnect Wi-Fi or wait for the active radio operation.";
    case WIFI_HOTSPOT_UNSUPPORTED:return "Hotspot unsupported by this driver or kernel.";
    case WIFI_HOTSPOT_NO_UPLINK:return "No usable uplink; connect a network interface and obtain an IPv4 address first.";
    case WIFI_HOTSPOT_PERMISSION:return "Permission denied: hotspot administration requires an authorized user.";
    case WIFI_HOTSPOT_NO_ENTROPY:return "No secure entropy available; cannot generate secure credentials or WPA2 key material.";
    case WIFI_HOTSPOT_NOT_RUNNING:return "Hotspot is not running; enable it first.";
    case WIFI_HOTSPOT_NO_PASSWORD:return "No configured password; use HOTSPOT SETPASSWD before MODE PASSWORD.";
    case WIFI_HOTSPOT_ABI_MISMATCH:return "Incompatible hotspot status ABI; rebuild kernel, driver, WIFI.LIB and WIFI.BIN together. The operation may already have taken effect.";
    default:return "Hotspot operation failed; inspect the numeric result.";
    }
}
static void bounded_text(const char* value,usize capacity) {
    for(usize i=0;i<capacity&&value[i];i++) {
        u8 ch=(u8)value[i];char part[2]={ch>=32&&ch<127?(char)ch:'?',0};text(part);
    }
}
static void ip_address(const u8* address) {
    for(u32 i=0;i<4;i++){if(i)text(".");number(address[i]);}
}
static int hotspot_diagnostics(const struct WifiHotspotStatus* s) {
    if(s->active||s->clients||s->rx_packets||s->tx_packets||s->dropped||s->driver_dropped||s->rx_dropped||
       s->rx_queue_dropped||s->tx_queue_dropped||s->tx_busy||s->tx_acked||s->tx_retries||s->tx_failed||
       s->tx_pending||s->rx_pending||s->router_dropped_malformed||s->router_dropped_policy||
       s->router_dropped_full||s->router_dropped_expired||s->router_tx_errors||s->router_tx_busy||
       s->router_pending||s->router_downstream_pending||s->router_downstream_busy||
       s->router_downstream_retries||s->router_downstream_expired||s->router_downstream_full)return 1;
    for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++) {
        const struct WifiHotspotClient* c=&s->stations[i];
        if(c->associated||c->authorized||c->rx_packets||c->tx_packets||c->tx_acked||c->tx_retries||c->tx_failed)return 1;
    }
    return 0;
}
static void hotspot_command(const struct KernelApi* api,const char* args) {
    struct WifiHotspotCommand command;
    struct WifiHotspotStatus status={0};
    struct WifiHotspotPassword password={0};
    struct WifiHotspotMode mode={0};
    struct WifiHotspotOtpRequest request={0};
    struct WifiHotspotOtp otp={0};
    const char* error=wifi_parse_hotspot(args,&command);
    if(error){api->print("WIFI HOTSPOT: ");api->print(error);api->print("\n");api->print(hotspot_usage);goto clear;}
    const void* input=0;void* output=&status;usize capacity=sizeof(status);
    if(command.operation==WIFI_HOTSPOT_ENABLE)input=&command.config;
    if(command.operation==WIFI_HOTSPOT_SETPASSWD) {
        password.size=sizeof(password);
        for(usize i=0;i<sizeof(password.password);i++)password.password[i]=command.config.password[i];
        input=&password;
    }
    if(command.operation==WIFI_HOTSPOT_MODE){mode.size=sizeof(mode);mode.mode=command.config.mode;input=&mode;}
    if(command.operation==WIFI_HOTSPOT_OTP) {
        request.size=sizeof(request);request.timeout_seconds=command.timeout_seconds;input=&request;
        output=&otp;capacity=sizeof(otp);
    }
    if((command.operation==WIFI_HOTSPOT_ENABLE||command.operation==WIFI_HOTSPOT_MODE)&&command.config.mode==WIFI_HOTSPOT_OPEN)
        text("WARNING: OPEN mode has no encryption; nearby devices can join and observe unencrypted traffic.\n");
    int rc=api->wifi_control?api->wifi_control(command.operation,input,output,capacity):WIFI_HOTSPOT_UNSUPPORTED;
    wifi_secret_clear(&password,sizeof(password));wifi_secret_clear(&command.config,sizeof(command.config));
    u32 returned_size=command.operation==WIFI_HOTSPOT_OTP?otp.size:status.size;
    int mismatch=wifi_hotspot_result_mismatch(rc,returned_size,capacity);
    if(returned_size!=capacity)wifi_secret_clear(output,capacity);
    if(mismatch)rc=WIFI_HOTSPOT_ABI_MISMATCH;
    text("SDOS Wi-Fi hotspot report\n");field("Result: ",(u32)rc);
    if(command.operation!=WIFI_HOTSPOT_OTP) {
        text("Stage: ");bounded_text(status.stage,sizeof(status.stage));text("\n");
    }
    if(rc){text(hotspot_error(rc));text("\n");}
    else if(command.operation==WIFI_HOTSPOT_OTP) {
        text("Single-use OTP generated. Lifetime: ");number(otp.timeout_seconds);text(" seconds.\n");
        text("Credential intentionally omitted from this report; displayed separately on the console.\n");
        text("OTP generation does not change mode. PASSWORD accepts password + OTP; OTP mode accepts OTP only.\n");
    } else {
        text("State: ");text(status.active?"active":"disabled");text("\nSSID: ");bounded_text(status.ssid,sizeof(status.ssid));text("\nMode: ");
        text(status.mode==WIFI_HOTSPOT_OPEN?"OPEN (NO ENCRYPTION)":status.mode==WIFI_HOTSPOT_PASSWORD?
            "PASSWORD (configured password + single-use OTP)":status.mode==WIFI_HOTSPOT_OTP_ONLY?"OTP (single-use OTP only)":"unknown");
        text("\nChannel: ");number(status.channel);text("\nClients: ");number(status.clients);
        text(" / ");number(WIFI_HOTSPOT_MAX_CLIENTS);text(" slots");
        text("\nUplink: ");text(status.uplink_ready?"ready":"unavailable");text("\nAP IPv4: ");ip_address(status.address);
        text("\nNetmask: ");ip_address(status.netmask);text("\nUplink IPv4: ");ip_address(status.uplink_address);
        text("\nMAC: ");mac_address(status.mac);text("\nOTP available: ");text(status.otp_available?"yes":"no");
        text("\nOTP remaining seconds: ");number(status.otp_seconds_left);text("\n");
        if(status.error){field("Last error: ",(u32)status.error);text(hotspot_error(status.error));text("\n");}
        if(hotspot_diagnostics(&status)) {
        text("Packets RX: ");number(status.rx_packets);text("  TX: ");number(status.tx_packets);text("  dropped: ");number(status.dropped);text("\n");
        text("Driver dropped: ");number(status.driver_dropped);text("  RX dropped: ");number(status.rx_dropped);
        text("  RX queue dropped: ");number(status.rx_queue_dropped);
        text("\nTX busy: ");number(status.tx_busy);text("  TX queue dropped: ");number(status.tx_queue_dropped);
        text("\nDriver TX ACKed: ");number(status.tx_acked);text("  retries: ");number(status.tx_retries);
        text("  failed: ");number(status.tx_failed);text("\nPending RX: ");number(status.rx_pending);
        text("  TX (software + DMA): ");number(status.tx_pending);
        text("\nRouter dropped malformed: ");number(status.router_dropped_malformed);
        text("  policy: ");number(status.router_dropped_policy);text("  full: ");number(status.router_dropped_full);
        text("  expired: ");number(status.router_dropped_expired);
        text("\nRouter TX errors: ");number(status.router_tx_errors);text("  upstream busy: ");number(status.router_tx_busy);
        text("  pending (up + down): ");number(status.router_pending);
        text("\nRouter downstream pending: ");number(status.router_downstream_pending);
        text("  busy: ");number(status.router_downstream_busy);text("  retries: ");number(status.router_downstream_retries);
        text("  expired: ");number(status.router_downstream_expired);text("  full: ");number(status.router_downstream_full);text("\n");
        text("Client PHY rates/capabilities are not measured throughput; zero means not reported.\n");
        for(u32 i=0;i<WIFI_HOTSPOT_MAX_CLIENTS;i++) {
            const struct WifiHotspotClient* client=&status.stations[i];
            if(!client->associated&&!client->authorized)continue;
            text("Client ");mac_address(client->mac);text("  ");ip_address(client->address);
            text(client->authorized?" authorized":" not authorized");text(client->used_otp?" (OTP)":"");
            text(" session ");number(client->session_id);text("\n");
            text("  PHY TX: ");number(client->tx_rate_kbps);text(" kbps; maximum: ");number(client->tx_max_kbps);
            text(client->ht20?" kbps (HT20)":" kbps (legacy)");
            text("; ACKed: ");number(client->tx_acked);text(" retries: ");number(client->tx_retries);
            text(" failed: ");number(client->tx_failed);text("\n");
        }
        }
    }
    api->print(report);
    if(*command.output)api->print(api->fs_write_file&&api->fs_write_file(command.output,report,used)==0?
                                 "Hotspot report saved (no credentials).\n":"Could not save hotspot report.\n");
    /* Never append an OTP to the persistent report buffer, even on write failure. */
    if(!rc&&command.operation==WIFI_HOTSPOT_OTP) {
        usize length=wifi_bounded_length(otp.password,sizeof(otp.password));int valid=length>=8&&length<sizeof(otp.password);
        for(usize i=0;i<length;i++)if((u8)otp.password[i]<32||(u8)otp.password[i]>126)valid=0;
        if(valid){api->print("Single-use OTP: ");api->print(otp.password);api->print("\n");}
        else api->print("Kernel returned an invalid OTP; credential not displayed.\n");
    }
clear:
    wifi_secret_clear(&command,sizeof(command));wifi_secret_clear(&password,sizeof(password));
    wifi_secret_clear(&mode,sizeof(mode));wifi_secret_clear(&request,sizeof(request));wifi_secret_clear(&otp,sizeof(otp));
}
static void connection_command(const struct KernelApi* api,const char* command,const char* args) {
    struct WifiConnectRequest request={0};struct WifiConnectionStatus status={0};char output[256]={0};u32 operation;
    if(equal(command,"CONNECT")) {
        operation=WIFI_CONTROL_CONNECT;
        if(wifi_parse_connect(args,&request,output,sizeof(output))) {
            api->print("WIFI CONNECT \"SSID\" \"PASSWORD\" [--bssid AA:BB:CC:DD:EE:FF] [--legacy] [-o /wifi-connect.txt]\n"
                       "WIFI CONNECT \"SSID\" --open [--bssid AA:BB:CC:DD:EE:FF]\n"
                       "WPA2-PSK/CCMP: password 8-63 characters, or a 64-hex-digit PSK.\n"
                       "HT20 is attempted automatically. --legacy disables 802.11n for troubleshooting.\n");
            goto clear;
        }
    } else {
        operation=equal(command,"STATUS")?WIFI_CONTROL_STATUS:WIFI_CONTROL_DISCONNECT;
        while(*args==' ')args++;
        if(args[0]=='-'&&args[1]=='o'&&args[2]==' '){args+=3;while(*args==' ')args++;if(!join(output,sizeof(output),"",args))goto clear;}
        else if(*args){api->print("Use WIFI STATUS [-o /wifi-status.txt] or WIFI DISCONNECT.\n");goto clear;}
    }
    if(!api->wifi_control){api->print("Wi-Fi connection API unavailable; rebuild the kernel.\n");goto clear;}
    int rc=api->wifi_control(operation,&request,&status,sizeof(status));
    text("SDOS Wi-Fi connection report\n");field("Result: ",(u32)rc);
    text("State: ");text(status.connected?"connected":"not connected");text("\nStage: ");text(status.stage);text("\n");
    text("SSID: ");text(status.ssid);text("\nBSSID: ");mac_address(status.bssid);text("\nMAC: ");mac_address(status.mac);text("\n");
    field("Channel: ",status.channel);field("Association ID / AP rejection status: ",status.aid);
    field("TX submitted: ",status.tx_submitted);field("TX DMA completed: ",status.tx_completed);field("Last TX status: ",status.tx_status);
    field("RX frames: ",status.rx_frames);
    field("Last TX PHY status: ",status.tx_phy_status);
    text("Adaptive data TX rate: ");number(status.tx_rate_kbps);text(" kbit/s (1 Mbps fallback)\n");
    text("Data TX ACKed: ");number(status.tx_acked);text("  retries: ");number(status.tx_retries);
    text("  failed: ");number(status.tx_failed);text("\n");
    text("Association mode: ");text(status.ht20?"802.11n HT20 (one stream)":"legacy 802.11b/g");text("\n");
    if(status.ht_fallback)text("HT association rejected/timed out; retried legacy mode.\n");
    text("Mutual TX capability: ");number(status.tx_max_kbps);text(" kbit/s\n");
    text("Last AP data RX rate: ");number(status.rx_rate_kbps);text(" kbit/s\n");
    text("Ethernet bytes RX: ");number(status.rx_bytes);text("  TX: ");number(status.tx_bytes);text("\n");
    text("Rates are PHY rates, not download throughput. HT40/150 Mbps is not enabled.\n");
    text("WPA2 / EAPOL diagnostics\n");
    field("Handshake state (0=M1 wait, 1=M3 wait, 2=keys verified): ",status.handshake_state);
    field("EAPOL RX: ",status.eapol_rx);field("EAPOL TX (including Start): ",status.eapol_tx);
    field("EAPOL-Start retries: ",status.eapol_starts);field("EAPOL ignored: ",status.eapol_ignored);
    field("EAPOL MIC failures: ",status.eapol_mic_failures);
    field("AP data frames: ",status.rx_ap_data);field("RX filtered: ",status.rx_filtered);
    field("RX invalid LLC: ",status.rx_bad_llc);field("RX bad DMA/FCS frames: ",status.rx_bad_frames);
    field("Last AP data frame control: ",status.last_rx_fc);field("Last DMA RX status: ",status.last_rx_status);
    field("Last EAPOL version: ",status.last_eapol_version);field("Last EAPOL type: ",status.last_eapol_type);
    field("Last EAPOL descriptor: ",status.last_eapol_descriptor);field("Last EAPOL key info: ",status.last_eapol_key_info);
    field("Last EAPOL declared body bytes: ",status.last_eapol_length);field("Last EAPOL received bytes: ",status.last_eapol_bytes);
    static const char* reasons[]={"none","length/truncation","header version","not EAPOL-Key","not RSN descriptor",
        "key-data length/format","unsupported key flags/cipher","key length","replay counter","handshake state",
        "MIC mismatch","ANonce mismatch","AES key unwrap integrity","RSN/GTK mismatch"};
    text("Last EAPOL rejection: ");text(status.last_eapol_reject<sizeof(reasons)/sizeof(reasons[0])?reasons[status.last_eapol_reject]:"unknown");text("\n");
    if(status.connected) {
        struct NetDebugInfo debug={0};if(api->net_get_debug&&api->net_get_debug(&debug)==0) {
            text("IPv4: ");for(u32 i=0;i<4;i++){if(i)text(".");number(debug.ip[i]);}text("\n");
            field("DHCP state: ",debug.dhcp_state);
            if(debug.dhcp_state!=3)text("Associated and authorized, but DHCP has not supplied an address yet. NET PING retries DHCP.\n");
        }
    }
    if(rc==-2)text("Another Wi-Fi operation/connection is active. Use WIFI DISCONNECT first.\n");
    if(!rc&&operation==WIFI_CONTROL_DISCONNECT)text("Disconnected; previous Ethernet backend restored.\n");
    text("Summary: ");text(status.connected?"connected":"not connected");text(" (result ");hex((u32)rc);text(")\n");
    if(*status.stage){text(status.stage);text("\n");}
    api->print(report);
    if(*output)api->print(api->fs_write_file&&api->fs_write_file(output,report,used)==0?"Wi-Fi report saved.\n":"Could not save Wi-Fi report.\n");
clear:
    for(usize i=0;i<sizeof(request);i++)((volatile u8*)&request)[i]=0;
}
void app_main(const struct KernelApi* api) {
    const char* args=api->get_command_line?api->get_command_line():"";
    char command[32],output[256];usize n=0;used=0;output[0]=0;
    while(*args==' '||*args=='\t')args++;
    while(*args && *args!=' ' && *args!='\t' && n+1<sizeof(command))command[n++]=*args++;
    if(*args&&*args!=' '&&*args!='\t'){api->print("WIFI: command too long. Use WIFI HELP.\n");return;}
    command[n]=0;
    while(*args==' '||*args=='\t')args++;
    if(equal(command,"HOTSPOT")){hotspot_command(api,args);return;}
    if(equal(command,"CONNECT")||equal(command,"STATUS")||equal(command,"DISCONNECT")){connection_command(api,command,args);return;}
    if(args[0]=='-' && (args[1]=='o'||args[1]=='O') && args[2]==' ') {
        args+=3;while(*args==' ')args++;
        if(!join(output,sizeof(output),"",args) || !*output){api->print("WIFI: invalid output path.\n");return;}
    } else if(*args && !equal(command,"CONNECT")){api->print("WIFI: use -o /path.txt to save the complete report.\n");return;}
    if(!*command || equal(command,"?") || equal(command,"HELP")) {
        api->print("WIFI INFO [-o /wifi.txt]\nWIFI DRIVERS | WIFI FIRMWARE\nWIFI TEST [-o /wifi-test.txt]\n"
                   "TEST uploads and verifies firmware SRAM, then restores the core to reset. No RF transmission.\n"
                   "WIFI SCAN [-o /wifi-scan.txt] | WIFI LIST\n"
                   "SCAN/LIST listens for networks using the BCM4313 radio. Esc cancels.\n"
                   "WIFI CONNECT \"SSID\" \"PASSWORD\" [--bssid AA:BB:CC:DD:EE:FF] [-o /wifi-connect.txt]\n"
                   "WIFI CONNECT \"SSID\" --open | WIFI STATUS [-o /wifi-status.txt] | WIFI DISCONNECT\n"
                   "BCM4313 client TX is adaptive with 1 Mbps fallback; channels 1-11.\n"
                   "Supports open or WPA2-PSK/CCMP; not WPA3, Enterprise, TKIP, WEP or required PMF.\n");
        api->print(hotspot_usage);return;
    }
    if(!equal(command,"INFO") && !equal(command,"DRIVERS") && !equal(command,"FIRMWARE") && !equal(command,"TEST") &&
       !equal(command,"LIST") && !equal(command,"SCAN") && !equal(command,"CONNECT") && !equal(command,"DISCONNECT")) {
        api->print("Unknown WIFI command. Use WIFI HELP.\n");return;
    }
    text("SDOS Wi-Fi bring-up report\n");
    if(!api->fs_list_dir || !api->lib_open || !api->lib_get_export || !api->lib_close) {
        api->print("WIFI: library/filesystem API unavailable.\n");return;
    }
    struct FsDirEntry entry;u32 drivers=0,detected=0;
    for(usize i=0;i<128 && api->fs_list_dir("/SDOS/DRIVERS/WIFI",i,&entry)!=0;i++) {
        if(entry.is_directory)continue;
        usize length=0;while(entry.name[length])length++;
        if(length<4 || !equal(entry.name+length-4,".LIB"))continue;
        char path[256];if(!join(path,sizeof(path),"/SDOS/DRIVERS/WIFI/",entry.name))continue;
        int handle=api->lib_open(path);
        text("\nDriver: ");text(path);text("\n");
        if(handle<=0){field("Library loader error: ",(u32)handle);continue;}
        wifi_driver_api_fn version=(wifi_driver_api_fn)api->lib_get_export(handle,"wifi_driver_api");
        wifi_probe_fn probe=(wifi_probe_fn)api->lib_get_export(handle,"wifi_probe");
        wifi_firmware_fn firmware=(wifi_firmware_fn)api->lib_get_export(handle,"wifi_firmware_check");
        if(!version || version()!=WIFI_DRIVER_ABI || !probe) {
            text("Unsupported Wi-Fi driver ABI.\n");api->lib_close(handle);continue;
        }
        drivers++;
        const struct WifiManagementApi* (*management)(void)=
            (const struct WifiManagementApi* (*)(void))api->lib_get_export(handle,"wifi_management_api");
        if(management && management()->version>=2U && management()->version<=3U)
            text("Management engine: passive scan, open-system authentication/association.\n"
                 "BCM4313 receive backend with experimental WPA2/TX connection support.\n");
        struct WifiInfo info;int result=probe(&info,sizeof(info));
        if(result<0)field("Probe error: ",(u32)result);
        text("Stage: ");text(info.stage);text("\n");
        if(info.detected) {
            detected++;text("PCI: ");hex(info.bus);text(":");hex(info.slot);text(".");number(info.function);text("\n");
            field("PCI revision: ",info.revision);field("Subsystem: ",info.subsystem);field("BAR0: ",info.bar);
            field("Power state: ",info.power_state);field("ChipCommon ID: ",info.chip_id);
            field("Chip status: ",info.chip_status);field("EROM: ",info.erom);
            field("D11 revision: ",info.d11_revision);field("D11 reset: ",info.d11_reset);field("D11 IOCTL: ",info.d11_ioctl);
            text("NVM: ");text(info.nvm_status==1?"CRC verified":info.nvm_status==2?"CRC/format invalid":"not read (OTP-only or unavailable)");text("\n");
            text("NVM source: ");text(info.nvm_source==2?"OTP hardware region":info.nvm_source==1?"external SPROM":"unavailable");text("\n");
            field("ChipCommon capabilities: ",info.cc_capabilities);field("OTP status: ",info.otp_status);
            field("OTP layout: ",info.otp_layout);field("NVM shadow offset: ",info.nvm_offset);
            if(info.nvm_status==1) {
                field("Board revision: ",info.board_revision);field("Board flags: ",info.board_flags);field("Board flags 2: ",info.board_flags2);
                text("Regulatory country: ");text(info.country[0]?info.country:"unset (must not guess transmit limits)");text("\n");
                text("MAC: ");const char* digits="0123456789ABCDEF";
                for(u32 j=0;j<6;j++){char part[3]={digits[info.mac[j]>>4],digits[info.mac[j]&15],0};if(j)text(":");text(part);}text("\n");
            }
            for(u32 j=0;j<info.core_count && j<WIFI_MAX_CORES;j++) {
                text("Core ");hex(info.cores[j].id);text(" rev ");number(info.cores[j].revision);
                text(" at ");hex(info.cores[j].address);text(" wrapper ");hex(info.cores[j].wrapper);text("\n");
            }
        }
        if(firmware) {
            struct WifiFirmwareInfo fw;int status=firmware(api,&fw);
            if(status){field("Firmware validation error: ",(u32)status);text("Check ");text(WIFI_FIRMWARE_DIR);text("\n");}
            else {
                text("Firmware: valid, ");number(fw.bytes);text(" bytes, ");number(fw.entries);text(" regions\n");
                text("LCN microcode: ");number(fw.lcn_bytes);text(" bytes; version ");number(fw.major);text(".");number(fw.minor);text("\n");
                text("Firmware is available; radio operation is not initialized.\n");
            }
        }
        if(equal(command,"TEST") && info.detected) {
            wifi_firmware_test_fn test=(wifi_firmware_test_fn)api->lib_get_export(handle,"wifi_firmware_test");
            if(!test)text("Firmware SRAM test export unavailable; rebuild BCM4313.LIB.\n");
            else {
                api->print("Testing BCM4313 firmware SRAM with radio and DMA disabled...\n");
                struct WifiFirmwareTest state;
                int rc=test(api,&state,sizeof(state));
                field("Firmware SRAM test result: ",(u32)rc);
                text("Test stage: ");text(state.stage);text("\n");
                field("Verified firmware bytes: ",state.verified_bytes);
                field("Failed SRAM byte offset: ",state.failed_offset);
                field("Expected word: ",state.expected);field("Read-back word: ",state.actual);
                field("D11 test reset: ",state.reset);field("D11 test IOCTL: ",state.ioctl);
                text("Original D11 reset/clock state restored: ");text(state.restored?"yes":"no / test not started");text("\n");
            }
        }
        if((equal(command,"SCAN") || equal(command,"LIST")) && info.detected) {
            wifi_scan_fn scan=(wifi_scan_fn)api->lib_get_export(handle,"wifi_scan");
            if(!scan)text("Hardware scan export unavailable; rebuild BCM4313.LIB.\n");
            else {
                struct WifiScanResult state={0};
                int rc=scan(api,&state,sizeof(state));
                field("Hardware scan result: ",(u32)rc);text("Scan stage: ");text(state.stage);text("\n");
                field("D11 reset before: ",state.reset_before);field("D11 reset status before: ",state.reset_status_before);
                field("D11 IOCTL before: ",state.ioctl_before);field("D11 reset after: ",state.reset_after);
                field("D11 reset status after: ",state.reset_status_after);field("D11 IOCTL after: ",state.ioctl_after);
                field("PHY version: ",state.phy_version);field("Radio ID: ",state.radio_id);
                field("Last channel: ",state.channel);field("Received frames: ",state.received);field("Rejected frames: ",state.rejected);
                field("MAC control: ",state.maccontrol);field("MAC status: ",state.macstatus);field("PSM debug: ",state.psmdebug);
                field("Clock status: ",state.clock);field("RX DMA status0: ",state.rxstatus0);field("RX DMA status1: ",state.rxstatus1);
                field("Receive IOCTL: ",state.receive_ioctl);field("PHY debug: ",state.phydebug);
                field("DMA requires aligned ring: ",state.dma_align_required);
                field("DMA expected ring: ",state.dma_expected_base);field("DMA control: ",state.dma_control);
                field("DMA base low: ",state.dma_base_low);field("DMA base high: ",state.dma_base_high);
                field("DMA posted pointer: ",state.dma_pointer);field("DMA interrupt bits observed: ",state.dma_irq_status);
                field("MAC channel status: ",state.mac_channel_status);field("PCI command/status: ",state.pci_status);
                field("First buffer length: ",state.rx_first_length);
                field("PHY debug bits observed: ",state.phydebug_seen);
                text("Hardware RF disable observed: ");text(state.phydebug_seen&0x10000U?"yes":"no");text("\n");
                if(state.receive_diagnostics) {
                    field("PHY receive control (410): ",state.phy_receive_control);
                    field("PHY RF override (4B0): ",state.phy_rf_override);
                    field("PHY RF override value (4B1): ",state.phy_rf_override_value);
                    field("Firmware RX starts: ",state.mac_rx_start);field("Firmware bad PLCP: ",state.mac_bad_plcp);
                    field("Firmware bad FCS: ",state.mac_bad_fcs);field("Firmware beacons: ",state.mac_beacons);
                    field("Firmware RX FIFO overflow: ",state.mac_rx_overflow);
                }
                text("Controller stopped/restored: ");text(state.restored?"yes":"not confirmed / scan not started");text("\n");
                text(rc?"\nSCAN FAILED; any entries below are partial.\nNETWORKS FOUND: ":"\nNETWORKS FOUND: ");
                number(state.count);text("\nCH  BSSID              SECURITY  SSID\n");
                for(u32 j=0;j<state.count && j<WIFI_SCAN_MAX;j++) {
                    struct WifiNetwork* net=&state.networks[j].network;
                    number(net->channel);text("  ");mac_address(net->bssid);text("  ");text(net->security==3?"WPA2/RSN":net->security==2?"WPA":net->security==1?"PRIVACY":"OPEN");text("  ");
                    if(!net->ssid_length)text("<hidden>");
                    for(u32 k=0;k<net->ssid_length && k<32U;k++) {
                        u8 ch=(u8)net->ssid[k];char s[2]={(ch>=32U && ch<127U)?(char)ch:'?',0};text(s);
                    }
                    text("\n");
                }
            }
        }
        api->lib_close(handle);
    }
    text("\nDriver libraries: ");number(drivers);text("; detected adapters: ");number(detected);text("\n");
    text("Passive scans stop the radio before returning. No association or network configuration changed.\n");
    api->print(report);
    if(*output)api->print(api->fs_write_file && api->fs_write_file(output,report,used)==0?
                         "Wi-Fi report saved.\n":"WIFI: could not save report.\n");
}
