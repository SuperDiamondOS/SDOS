#ifndef ROUTERSPOT_H
#define ROUTERSPOT_H
#include "user_api.h"
#include "wifi_validation.h"
#include "wifi_router.h"
typedef unsigned long long u64;

#define RS_CLIENTS 8
#define RS_REQUEST 4096
#define RS_RESPONSE 24576
#define RS_MSS 536
#define RS_SESSIONS 8
#define RS_SESSION_MS 600000U
#ifndef RS_KDF_ROUNDS
#define RS_KDF_ROUNDS 600000U
#endif
#define RS_HOST "192.168.8.1"
#define RS_ORIGIN "http://" RS_HOST
#define RS_DIRECTORY "/home/_system/AppData/routerspot"
#define RS_DEVICE_MAX 256U
#define RS_ADMINS 7
enum { F_PASSWORD,F_CSRF,F_MODE,F_WIFI,F_CONFIRM,F_OPEN,F_SSID,F_SECRET,F_ADMIN_CONFIRM,F_ROUTE,F_ADDRESS,F_CHANNEL,F_ENABLED,F_RESET,F_MAC,F_ACTION,F_LABEL,F_PORT1,F_PORT2,F_PORT3,F_PORT4,F_PORT5,F_PORT6,F_PORT7,F_PORT8,F_USERNAME,F_STEP,F_REVISION,F_UPLINK,F_QUOTA_SCOPE,F_QUOTA_PERIOD,F_INTERVAL,F_ANCHOR,F_LIMIT_UP,F_LIMIT_DOWN,F_LIMIT_TOTAL,F_RATE_UP,F_RATE_DOWN,F_PRIORITY,F_HIDDEN,F_GUEST,F_DEVICE_ID,F_COUNT };
struct RsForm {char value[F_COUNT][128];u64 seen;};

struct RsAdmin { char name[25]; u8 salt[16],hash[32]; };

/* App-owned persistent schema; the backend converts this to the public router ABI. */
struct RsSettings {
    u32 setup_complete,kdf_rounds,device_epoch;
    u32 router_mode,wan_port,lan_ports,wifi_enabled;
    u32 guest_mode;
    u8 address[4],salt[16],hash[32],port_mac[8][6];
    struct WifiHotspotConfig wifi;
    u32 mode_locked,ethernet_locked;
    u32 setup_stage,setup_revision;
    struct RsAdmin admins[RS_ADMINS];
};
struct RsRemembered {
    u8 mac[6],ip[4],reserved_ip[4];
    u32 first_seen,last_seen,blocked,online,dirty,last_save;
    char label[49];
    char id[17];
    struct WifiDevicePolicy policy;
    struct WifiDeviceUsage usage;
    struct WifiDeviceInfo detail;
    u32 policy_loaded,policy_error,usage_dirty,last_usage_save,detail_seen;
};

struct RsWifi {
    wifi_lib_hotspot_enable_fn enable;
    wifi_lib_hotspot_status_fn status;
    wifi_lib_hotspot_setpasswd_fn password;
    wifi_lib_hotspot_mode_fn mode;
    int (*create)(const struct KernelApi*,const struct WifiVirtualConfig*,struct WifiVirtualDevice*,usize);
    int (*recv)(const struct KernelApi*,u32,struct WifiVirtualPacket*,usize);
    int (*send)(const struct KernelApi*,const struct WifiVirtualPacket*);
    int (*close)(const struct KernelApi*,u32);
    int (*vstatus)(const struct KernelApi*,u32,struct WifiVirtualDevice*,usize);
    wifi_lib_hotspot_disable_fn disable;
    int (*router_configure)(const struct KernelApi*,const struct WifiRouterConfig*,struct WifiRouterStatus*,usize);
    int (*router_status)(const struct KernelApi*,struct WifiRouterStatus*,usize);
    int (*router_start)(const struct KernelApi*,const struct WifiHotspotConfig*,struct WifiRouterStatus*,usize);
    int (*router_block)(const struct KernelApi*,const u8[6],u32);
    int (*router_reservations)(const struct KernelApi*,const struct WifiRouterReservations*);
    int (*device_get)(const struct KernelApi*,u32,struct WifiDeviceInfo*,usize);
    int (*device_policy)(const struct KernelApi*,const struct WifiDevicePolicy*);
    int (*device_restore)(const struct KernelApi*,const struct WifiDeviceUsage*);
};
struct RsClient {
    u32 state,generation,peer,rx_next,tx_next,tx_una,created,last,flight_at,wait_at,busy_at,auth_started;
    u8 ip[4],flight[RS_MSS];
    u16 port,mss,window,flight_length;
    u8 flight_flags,retries,peer_fin,fin_sent,flight_sent,tx_pending;
    u32 rx_length,response_length,response_offset;
    int answered,auth_wait;
    char request[RS_REQUEST+1],response[RS_RESPONSE];
    u16 local_port,advertised_window;
    u8 tls_closing,tls_ready;
    void* tls;
};
struct RsSession {
    u32 active,peer,created,admin_id,wizard_stage;
    u8 ip[4]; char token[65],csrf[65];
    struct RsSettings draft;
    u32 setup_authorized,has_form;
    char error[192];
    struct RsForm form;
    u32 secure;
};
struct RsRate { u32 active,peer,started,count; u8 ip[4]; };
struct RsApp {
    struct RsTls* tls;
    const struct KernelApi* api;
    struct RsWifi wifi;
    u32 handle,now,generation,last_check,last_login,login_seen;
    int fatal,auth_slot;
    u32 auth_generation;
    u8 address[4],salt[16],password_hash[32];
    struct RsClient clients[RS_CLIENTS];
    struct RsSession sessions[RS_SESSIONS];
    struct RsSession preauth[RS_SESSIONS];
    struct RsRate rates[RS_SESSIONS];
    struct WifiHotspotStatus hotspot;
    struct WifiRouterStatus router;
    struct RsSettings settings,stock,pending,setup;
    u32 setup_loaded,auth_started;
    char auth_token[65];
    char host[16],origin[32];
    u32 auth_kind,restart_at,restart_pending,inventory_at,device_count,inventory_failed;
    int storage_ready;
    int auth_pre,auth_admin;
    struct RsRemembered devices[RS_DEVICE_MAX];
    /* Optional backend hooks keep unsupported routing/blocking fail-closed. */
    int (*apply_router)(struct RsApp*,const struct RsSettings*);
    int (*block_client)(struct RsApp*,const u8[6],u32);
    int (*reserve_clients)(struct RsApp*,const struct WifiRouterReservations*);
};
struct RsText { char* data; u32 length,capacity; int error; };
void rs_zero(void*,usize);
void rs_copy(void*,const void*,usize);
void rs_move(void*,const void*,usize);
usize rs_len(const char*);
int rs_equal(const char*,const char*);
int rs_fold(const char*,const char*);
int rs_constant(const void*,const void*,usize);
void rs_text(struct RsText*,const char*);
void rs_number(struct RsText*,u32);
void rs_html(struct RsText*,const char*,usize);
int rs_random(u8*,usize);
int rs_hex_random(char[65]);
int rs_string(char*,u32,const char*);
void rs_hex(struct RsText*,const u8*,u32);
int rs_unhex(const char*,u8*,u32);
void rs_json_string(struct RsText*,const char*);
int rs_decimal(const char*,u32*);
int rs_ip_parse(const char*,u8[4]);
void rs_ip_text(struct RsText*,const u8[4]);
void rs_address(struct RsApp*);
int rs_settings_valid(const struct RsSettings*);
int rs_settings_load(struct RsApp*,const struct WifiHotspotConfig*);
int rs_settings_save(struct RsApp*,const struct RsSettings*);
int rs_settings_install(struct RsApp*,const struct RsSettings*);
int rs_reset_stock(struct RsApp*);
int rs_setup_rotate(struct RsApp*);
int rs_setup_save(struct RsApp*,struct RsSession*,const struct RsSettings*,u32);
void rs_setup_sync(struct RsApp*,struct RsSession*);
int rs_setup_resume(struct RsApp*,struct RsClient*,struct RsSession*,const char*);
int rs_setup_busy(const struct RsApp*,const struct RsSession*);
int rs_setup_start(struct RsApp*,struct RsClient*,const struct RsSettings*,const char*);
struct RsSession* rs_preauth(struct RsApp*,struct RsClient*,const char*);
struct RsSession* rs_preauth_issue(struct RsApp*,struct RsClient*);
int rs_store_read(const struct KernelApi*,const char*,char*,u32);
int rs_store_write(const struct KernelApi*,const char*,const char*);
void rs_inventory_load(struct RsApp*);
int rs_inventory_erase(struct RsApp*);
void rs_inventory_poll(struct RsApp*);
int rs_inventory_change(struct RsApp*,const char*,const char*,const char*);
int rs_inventory_resolve_id(const struct RsApp*,const char*,char[13]);
int rs_inventory_reserve(struct RsApp*,const char*,const char*);
int rs_inventory_apply_reservations(struct RsApp*);
int rs_inventory_validate(const struct RsApp*,const struct RsSettings*);
u32 rs_wall_time(struct RsApp*);
void rs_device_load(struct RsApp*,struct RsRemembered*);
void rs_device_poll(struct RsApp*);
void rs_device_checkpoint(struct RsApp*,int);
int rs_device_restore_all(struct RsApp*);
int rs_device_policy_save(struct RsApp*,const struct RsForm*);
int rs_device_policy_erase(struct RsApp*,const u8[6]);
void rs_device_json(struct RsApp*,struct RsClient*,u32);
void rs_device_page(struct RsApp*,struct RsClient*,struct RsSession*,const char*);
void rs_device_script(struct RsClient*);
void rs_wifi_script(struct RsClient*);
void rs_device_details(struct RsText*,const struct RsRemembered*);
void rs_device_policy_form(struct RsText*,const struct RsSession*,const struct RsRemembered*,u32);
int rs_decimal64(const char*,u64*);
void rs_number64(struct RsText*,u64);
void rs_inventory_page(struct RsApp*,struct RsClient*,struct RsSession*,u32);
int rs_backend_start(struct RsApp*);
int rs_backend_setup_guard(struct RsApp*,u32);
void rs_backend_poll(struct RsApp*);
int rs_backend_roles(struct RsApp*,struct RsSettings*,const char* const[8]);
int rs_backend_reachable(struct RsApp*,const struct RsSettings*);
int rs_backend_factory_bind(struct RsApp*,struct RsSettings*);
int rs_admin_name(const char*);
int rs_admin_index(const struct RsSettings*,const char*);
int rs_factory_allows(const struct RsApp*,const struct RsSettings*);
int rs_admin_start(struct RsApp*,struct RsClient*,int,const char*,const char*);
void rs_auth_named(struct RsApp*,struct RsClient*,const char*,const char*);
void rs_kdf_start(const char*,const u8[16],u32);
int rs_kdf_step(u32,u8[32]);
void rs_kdf_clear(void);
void rs_auth_start(struct RsApp*,struct RsClient*,const char*);
void rs_auth_poll(struct RsApp*);
struct RsSession* rs_session(struct RsApp*,struct RsClient*,const char*);
void rs_reply(struct RsClient*,int,const char*,const char*,const char*);
void rs_http(struct RsApp*,struct RsClient*);
void rs_tcp_input(struct RsApp*,const struct WifiVirtualPacket*);
void rs_tcp_poll(struct RsApp*);
int rs_poll(struct RsApp*);
void rs_cleanup(struct RsApp*);
int rs_tls_init(struct RsApp*);
int rs_tls_address(struct RsApp*);
void rs_tls_cleanup(struct RsApp*);
int rs_tls_accept(struct RsApp*,struct RsClient*);
u32 rs_tls_capacity(struct RsApp*,struct RsClient*);
u32 rs_tls_receive(struct RsApp*,struct RsClient*,const u8*,u32);
u32 rs_tls_send(struct RsApp*,struct RsClient*,u8*,u32);
int rs_tls_poll(struct RsApp*,struct RsClient*);
void rs_client_reset(struct RsApp*,struct RsClient*);
void rs_clients_reset(struct RsApp*);
int rs_secure(const struct RsClient*);
int rs_host_ok(const struct RsApp*,const struct RsClient*,const char*);
int rs_origin_ok(const struct RsApp*,const struct RsClient*,const char*,int);
const char* rs_cookie_name(const struct RsClient*,int);
void rs_cookie_header(struct RsText*,const struct RsClient*,int,const char*,u32);
u16 rs_checksum(const u8*,u32,u32);
u32 rs_tcp_sum(const u8*,u32);
#endif
