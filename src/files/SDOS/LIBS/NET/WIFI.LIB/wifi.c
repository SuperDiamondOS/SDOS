#include "wifi_validation.h"
static int control(const struct KernelApi* api,u32 operation,const void* request,
                   void* output,usize capacity,usize required) {
    if(!output||capacity<required)return WIFI_HOTSPOT_INVALID;
    wifi_secret_clear(output,required);
    int hotspot=operation>=WIFI_HOTSPOT_ENABLE&&operation<=WIFI_HOTSPOT_MODE;
    if(!hotspot)*(u32*)output=(u32)required;
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    int rc=api->wifi_control(operation,request,output,required);
    if(hotspot&&*(u32*)output!=required) {
        int mismatch=wifi_hotspot_result_mismatch(rc,*(u32*)output,required);
        wifi_secret_clear(output,required);return mismatch?WIFI_HOTSPOT_ABI_MISMATCH:rc;
    }
    return rc;
}
int wifi_connect_impl(const struct KernelApi* api,const struct WifiConnectRequest* request,
                      struct WifiConnectionStatus* status,usize capacity) {
    if(!request||!wifi_valid_ssid(request->ssid)||request->open>1||request->legacy>1||
       request->use_bssid>1||
       (request->open?request->password[0]!=0:!wifi_valid_password(request->password)))return WIFI_HOTSPOT_INVALID;
    if(request->use_bssid&&((request->bssid[0]&1)||
       !(request->bssid[0]|request->bssid[1]|request->bssid[2]|request->bssid[3]|request->bssid[4]|request->bssid[5])))return WIFI_HOTSPOT_INVALID;
    struct WifiConnectRequest copy=*request;
    int rc=control(api,WIFI_CONTROL_CONNECT,&copy,status,capacity,sizeof(*status));
    wifi_secret_clear(&copy,sizeof(copy));return rc;
}
int wifi_status_impl(const struct KernelApi* api,struct WifiConnectionStatus* status,usize capacity) {
    return control(api,WIFI_CONTROL_STATUS,0,status,capacity,sizeof(*status));
}
int wifi_disconnect_impl(const struct KernelApi* api,struct WifiConnectionStatus* status,usize capacity) {
    return control(api,WIFI_CONTROL_DISCONNECT,0,status,capacity,sizeof(*status));
}
int wifi_scan_impl(const struct KernelApi* api,struct WifiNetworkList* result,usize capacity) {
    return control(api,WIFI_CONTROL_SCAN,0,result,capacity,sizeof(*result));
}
int wifi_hotspot_enable_impl(const struct KernelApi* api,const struct WifiHotspotConfig* request,
                             struct WifiHotspotStatus* status,usize capacity) {
    if(!request||request->size!=sizeof(*request)||(request->flags&~WIFI_HOTSPOT_KNOWN_FLAGS)||!wifi_valid_ssid(request->ssid)||
       request->mode>WIFI_HOTSPOT_OTP_ONLY||
       ((request->mode==WIFI_HOTSPOT_PASSWORD||request->password[0])&&!wifi_valid_password(request->password)))return WIFI_HOTSPOT_INVALID;
    struct WifiHotspotConfig copy=*request;copy.size=sizeof(copy);
    int rc=control(api,WIFI_HOTSPOT_ENABLE,&copy,status,capacity,sizeof(*status));
    wifi_secret_clear(&copy,sizeof(copy));return rc;
}
int wifi_hotspot_disable_impl(const struct KernelApi* api,struct WifiHotspotStatus* status,usize capacity) {
    return control(api,WIFI_HOTSPOT_DISABLE,0,status,capacity,sizeof(*status));
}
int wifi_hotspot_status_impl(const struct KernelApi* api,struct WifiHotspotStatus* status,usize capacity) {
    return control(api,WIFI_HOTSPOT_STATUS,0,status,capacity,sizeof(*status));
}
int wifi_hotspot_setpasswd_impl(const struct KernelApi* api,const struct WifiHotspotPassword* request,
                                struct WifiHotspotStatus* status,usize capacity) {
    if(!request||request->size<sizeof(*request)||!wifi_valid_password(request->password))return WIFI_HOTSPOT_INVALID;
    struct WifiHotspotPassword copy=*request;copy.size=sizeof(copy);
    int rc=control(api,WIFI_HOTSPOT_SETPASSWD,&copy,status,capacity,sizeof(*status));
    wifi_secret_clear(&copy,sizeof(copy));return rc;
}
int wifi_hotspot_otp_impl(const struct KernelApi* api,u32 seconds,struct WifiHotspotOtp* result,usize capacity) {
    if(!result||capacity<sizeof(*result))return WIFI_HOTSPOT_INVALID;
    wifi_secret_clear(result,sizeof(*result));
    if(seconds>WIFI_HOTSPOT_MAX_OTP_SECONDS)return WIFI_HOTSPOT_INVALID;
    struct WifiHotspotOtpRequest request={sizeof(request),seconds?seconds:WIFI_HOTSPOT_DEFAULT_OTP_SECONDS};
    int rc=control(api,WIFI_HOTSPOT_OTP,&request,result,capacity,sizeof(*result));
    wifi_secret_clear(&request,sizeof(request));
    if(rc)wifi_secret_clear(result,sizeof(*result));
    return rc;
}
int wifi_hotspot_mode_impl(const struct KernelApi* api,u32 mode,struct WifiHotspotStatus* status,usize capacity) {
    if(mode>WIFI_HOTSPOT_OTP_ONLY)return WIFI_HOTSPOT_INVALID;
    struct WifiHotspotMode request={sizeof(request),mode};
    int rc=control(api,WIFI_HOTSPOT_MODE,&request,status,capacity,sizeof(*status));
    wifi_secret_clear(&request,sizeof(request));return rc;
}
static int virtual_result(const struct KernelApi* api,u32 op,const void* request,void* output,usize capacity,usize required) {
    if(!output||capacity<required)return WIFI_HOTSPOT_INVALID;
    wifi_secret_clear(output,required);
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    int rc=api->wifi_control(op,request,output,required);
    if((rc==0||rc==WIFI_VDEV_EMPTY)&&*(u32*)output!=required) {
        wifi_secret_clear(output,required);return WIFI_HOTSPOT_ABI_MISMATCH;
    }
    if(rc<0)wifi_secret_clear(output,required);
    return rc;
}
int wifi_vdev_create_impl(const struct KernelApi* api,const struct WifiVirtualConfig* config,struct WifiVirtualDevice* device,usize capacity) {
    if(!config||config->size!=sizeof(*config)||config->flags>WIFI_VDEV_HTTP_ONLY)return WIFI_HOTSPOT_INVALID;
    struct WifiVirtualConfig copy=*config;
    return virtual_result(api,WIFI_VDEV_CREATE,&copy,device,capacity,sizeof(*device));
}
int wifi_vdev_recv_impl(const struct KernelApi* api,u32 handle,struct WifiVirtualPacket* packet,usize capacity) {
    if(!handle)return WIFI_HOTSPOT_INVALID;
    struct WifiVirtualHandle request={sizeof(request),handle};
    int rc=virtual_result(api,WIFI_VDEV_RECV,&request,packet,capacity,sizeof(*packet));
    if(rc==0&&(packet->length>sizeof(packet->data)||packet->length<20||!packet->peer||packet->handle!=handle)) {
        wifi_secret_clear(packet,sizeof(*packet));return WIFI_HOTSPOT_ABI_MISMATCH;
    }
    return rc;
}
int wifi_vdev_send_impl(const struct KernelApi* api,const struct WifiVirtualPacket* packet) {
    if(!packet||packet->size!=sizeof(*packet)||!packet->handle||!packet->peer||packet->length<20||packet->length>sizeof(packet->data))return WIFI_HOTSPOT_INVALID;
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    return api->wifi_control(WIFI_VDEV_SEND,packet,0,0);
}
int wifi_vdev_close_impl(const struct KernelApi* api,u32 handle) {
    if(!handle)return WIFI_HOTSPOT_INVALID;
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    struct WifiVirtualHandle request={sizeof(request),handle};
    return api->wifi_control(WIFI_VDEV_CLOSE,&request,0,0);
}
int wifi_vdev_status_impl(const struct KernelApi* api,u32 handle,struct WifiVirtualDevice* device,usize capacity) {
    if(!handle)return WIFI_HOTSPOT_INVALID;
    struct WifiVirtualHandle request={sizeof(request),handle};
    return virtual_result(api,WIFI_VDEV_STATUS,&request,device,capacity,sizeof(*device));
}
static int router_result(const struct KernelApi* api,u32 op,const void* request,struct WifiRouterStatus* status,usize capacity){
    if(!status||capacity<sizeof(*status))return WIFI_HOTSPOT_INVALID;
    wifi_secret_clear(status,sizeof(*status));
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    int rc=api->wifi_control(op,request,status,sizeof(*status));
    if(wifi_hotspot_result_mismatch(rc,status->size,sizeof(*status))){
        wifi_secret_clear(status,sizeof(*status));return WIFI_HOTSPOT_ABI_MISMATCH;
    }
    /* A valid error snapshot contains useful stage/role diagnostics, no keys. */
    return rc;
}
int wifi_router_configure_impl(const struct KernelApi* api,const struct WifiRouterConfig* config,struct WifiRouterStatus* status,usize capacity) {
    if(!config||config->size!=sizeof(*config))return WIFI_HOTSPOT_INVALID;
    struct WifiRouterConfig copy=*config;
    return router_result(api,WIFI_ROUTER_CONFIGURE,&copy,status,capacity);
}
int wifi_router_status_impl(const struct KernelApi* api,struct WifiRouterStatus* status,usize capacity) {
    return router_result(api,WIFI_ROUTER_STATUS,0,status,capacity);
}
int wifi_router_start_impl(const struct KernelApi* api,const struct WifiHotspotConfig* config,struct WifiRouterStatus* status,usize capacity) {
    struct WifiHotspotConfig copy={0};
    if(config){if(config->size!=sizeof(*config)||(config->flags&~WIFI_HOTSPOT_KNOWN_FLAGS))return WIFI_HOTSPOT_INVALID;copy=*config;}
    int rc=router_result(api,WIFI_ROUTER_START,config?&copy:0,status,capacity);
    wifi_secret_clear(&copy,sizeof(copy));return rc;
}
int wifi_router_block_impl(const struct KernelApi* api,const u8 mac[6],u32 blocked) {
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    if(!mac||blocked>1)return WIFI_HOTSPOT_INVALID;
    struct WifiRouterBlock request={0};request.size=sizeof(request);request.blocked=blocked;
    for(u32 i=0;i<6;i++)request.mac[i]=mac[i];
    return api->wifi_control(WIFI_ROUTER_BLOCK,&request,0,0);
}
int wifi_router_reserve_impl(const struct KernelApi* api,const struct WifiRouterReservations* request) {
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    if(!request||request->size!=sizeof(*request)||request->count>WIFI_ROUTER_MAX_CLIENTS)return WIFI_HOTSPOT_INVALID;
    return api->wifi_control(WIFI_ROUTER_RESERVATIONS,request,0,0);
}
int wifi_device_get_impl(const struct KernelApi* api,u32 index,struct WifiDeviceInfo* output,usize capacity) {
    if(!output||capacity<sizeof(*output))return WIFI_HOTSPOT_INVALID;
    wifi_secret_clear(output,sizeof(*output));
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    struct WifiDeviceQuery request={sizeof(request),index};
    int rc=api->wifi_control(WIFI_ROUTER_DEVICE_QUERY,&request,output,sizeof(*output));
    if(!rc&&(output->size!=sizeof(*output)||output->index!=index||output->dhcp_prl_len>32))rc=WIFI_HOTSPOT_ABI_MISMATCH;
    if(rc)wifi_secret_clear(output,sizeof(*output));
    return rc;
}
int wifi_device_policy_impl(const struct KernelApi* api,const struct WifiDevicePolicy* policy) {
    if(!policy||policy->size!=sizeof(*policy))return WIFI_HOTSPOT_INVALID;
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    struct WifiDevicePolicy copy=*policy;
    return api->wifi_control(WIFI_ROUTER_DEVICE_POLICY,&copy,0,0);
}
int wifi_device_restore_impl(const struct KernelApi* api,const struct WifiDeviceUsage* usage) {
    if(!usage||usage->size!=sizeof(*usage))return WIFI_HOTSPOT_INVALID;
    if(!api||!api->wifi_control)return WIFI_HOTSPOT_UNSUPPORTED;
    struct WifiDeviceUsage copy=*usage;
    return api->wifi_control(WIFI_ROUTER_DEVICE_RESTORE,&copy,0,0);
}
