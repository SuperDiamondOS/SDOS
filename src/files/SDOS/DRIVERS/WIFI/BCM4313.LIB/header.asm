%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern bcm4313_api, bcm4313_probe, bcm4313_firmware, wifi_parse_beacon, wifi_rx_ethernet
extern bcm4313_firmware_test
extern wifi_management_api
extern bcm4313_scan
extern bcm4313_connect, bcm4313_status, bcm4313_disconnect, bcm4313_net_api
extern bcm4313_udp_api
extern net_tcp_api
extern bcm4313_hotspot_api
%macro EXPORT 3
 dw %1,0
 dd %3-$$
%%name: db %2,0
 times 24-($-%%name) db 0
%endmacro
db 'KLIB'
dw 2, 16
EXPORT 1,'wifi_driver_api',bcm4313_api
EXPORT 2,'wifi_probe',bcm4313_probe
EXPORT 3,'wifi_firmware_check',bcm4313_firmware
EXPORT 4,'wifi_parse_beacon',wifi_parse_beacon
EXPORT 5,'wifi_rx_ethernet',wifi_rx_ethernet
EXPORT 6,'wifi_firmware_test',bcm4313_firmware_test
EXPORT 7,'wifi_management_api',wifi_management_api
EXPORT 8,'wifi_scan',bcm4313_scan
EXPORT 9,'wifi_connect',bcm4313_connect
EXPORT 10,'wifi_status',bcm4313_status
EXPORT 11,'wifi_disconnect',bcm4313_disconnect
EXPORT 12,'wifi_net_api',bcm4313_net_api
EXPORT 13,'wifi_udp_api',bcm4313_udp_api
EXPORT 14,'net_tcp_api',net_tcp_api
EXPORT 15,'wifi_hotspot_api',bcm4313_hotspot_api
EXPORT 16, 'driver_shutdown', bcm4313_disconnect
_start: jmp bcm4313_api
section .note.GNU-stack noalloc noexec nowrite progbits
