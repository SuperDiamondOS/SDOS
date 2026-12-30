[BITS 64]
section .text.entry
global _start
; The linker resolves each relative export through a local jump stub.
%macro entry 2
dw 1,0
dd stub_%2-$$
%%name: db %1,0
times 24-($-%%name) db 0
%endmacro
db 'KLIB'
%ifdef USB_XHCI
dw 2,10
%elifdef USB_EHCI
dw 2,7
%else
dw 2,5
%endif
entry 'host_probe',probe
entry 'host_init',init
entry 'host_read_sector',read_sector
entry 'host_write_sector',write_sector
entry 'host_error',get_error_stage
%ifdef USB_XHCI
entry 'host_read_sectors',read_sectors
entry 'host_write_sectors',write_sectors
entry 'usb_hid_host',hid_host
entry 'usb_device_host',device_host
entry 'host_disk_recovery',disk_recovery
%elifdef USB_EHCI
entry 'host_read_sectors',read_sectors
entry 'host_write_sectors',write_sectors
%endif
_start:
%macro stub 1
extern usb_host_%1_impl
stub_%1: jmp usb_host_%1_impl
%endmacro
stub probe
stub init
stub read_sector
stub write_sector
stub get_error_stage
%ifdef USB_XHCI
stub read_sectors
stub write_sectors
extern usb_hid_host
stub_hid_host: jmp usb_hid_host
extern usb_device_host
stub_device_host: jmp usb_device_host
extern host_disk_recovery
stub_disk_recovery: jmp host_disk_recovery
%elifdef USB_EHCI
stub read_sectors
stub write_sectors
%endif
section .note.GNU-stack noalloc noexec nowrite progbits
