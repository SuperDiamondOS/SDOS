%ifndef SDOS_BITS
%define SDOS_BITS 32
%endif
[BITS SDOS_BITS]
section .text
global _start
extern wifi_connect_impl, wifi_status_impl, wifi_disconnect_impl, wifi_scan_impl
extern wifi_hotspot_enable_impl, wifi_hotspot_disable_impl, wifi_hotspot_status_impl
extern wifi_hotspot_setpasswd_impl, wifi_hotspot_otp_impl, wifi_hotspot_mode_impl
extern wifi_vdev_create_impl, wifi_vdev_recv_impl, wifi_vdev_send_impl, wifi_vdev_close_impl, wifi_vdev_status_impl
extern wifi_router_configure_impl, wifi_router_status_impl, wifi_router_start_impl, wifi_router_block_impl
extern wifi_router_reserve_impl
extern wifi_device_get_impl, wifi_device_policy_impl, wifi_device_restore_impl
%macro EXPORT 2
    dw %1, 0
    dd (entry_%1 - $$)
%%name:
    db %2, 0
    times 24 - ($ - %%name) db 0
%endmacro
db 'KLIB'
dw 2, 23
EXPORT 1, 'wifi_connect'
EXPORT 2, 'wifi_status'
EXPORT 3, 'wifi_disconnect'
EXPORT 4, 'wifi_scan'
EXPORT 5, 'wifi_hotspot_enable'
EXPORT 6, 'wifi_hotspot_disable'
EXPORT 7, 'wifi_hotspot_status'
EXPORT 8, 'wifi_hotspot_setpasswd'
EXPORT 9, 'wifi_hotspot_otp'
EXPORT 10, 'wifi_hotspot_mode'
EXPORT 11, 'wifi_vdev_create'
EXPORT 12, 'wifi_vdev_recv'
EXPORT 13, 'wifi_vdev_send'
EXPORT 14, 'wifi_vdev_close'
EXPORT 15, 'wifi_vdev_status'
EXPORT 16, 'wifi_router_configure'
EXPORT 17, 'wifi_router_status'
EXPORT 18, 'wifi_router_start'
EXPORT 19, 'wifi_router_block'
EXPORT 20, 'wifi_router_reserve'
EXPORT 21, 'wifi_device_get'
EXPORT 22, 'wifi_device_policy'
EXPORT 23, 'wifi_device_restore'
align 16, db 0
_start:
entry_1: jmp wifi_connect_impl
entry_2: jmp wifi_status_impl
entry_3: jmp wifi_disconnect_impl
entry_4: jmp wifi_scan_impl
entry_5: jmp wifi_hotspot_enable_impl
entry_6: jmp wifi_hotspot_disable_impl
entry_7: jmp wifi_hotspot_status_impl
entry_8: jmp wifi_hotspot_setpasswd_impl
entry_9: jmp wifi_hotspot_otp_impl
entry_10: jmp wifi_hotspot_mode_impl
entry_11: jmp wifi_vdev_create_impl
entry_12: jmp wifi_vdev_recv_impl
entry_13: jmp wifi_vdev_send_impl
entry_14: jmp wifi_vdev_close_impl
entry_15: jmp wifi_vdev_status_impl
entry_16: jmp wifi_router_configure_impl
entry_17: jmp wifi_router_status_impl
entry_18: jmp wifi_router_start_impl
entry_19: jmp wifi_router_block_impl
entry_20: jmp wifi_router_reserve_impl
entry_21: jmp wifi_device_get_impl
entry_22: jmp wifi_device_policy_impl
entry_23: jmp wifi_device_restore_impl
section .note.GNU-stack noalloc noexec nowrite progbits
