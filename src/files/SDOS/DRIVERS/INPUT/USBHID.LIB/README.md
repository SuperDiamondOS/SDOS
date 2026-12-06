# USB HID Mouse Support

The DWC2 and xHCI hosts support descriptor-described relative mice as well as
boot mouse formats. DWC2 uses USBHID.LIB for input delivery; x86 xHCI feeds the
kernel's existing pointer state alongside PS/2. MouseState is unchanged.
Rebuild both bootloader and kernel for the i686 retained-controller handoff.
Long mode loads the native xHCI library; it never calls 32-bit HID callbacks.

## Report Handling

- Inspect default alternate settings of every HID interface, including non-boot
  receiver interfaces. Do not assume interface zero or a particular VID/PID.
- Fetch the interface's report descriptor and select report protocol for boot
  mice when parsing succeeds. Only use boot fallback after successful
  SET_PROTOCOL(0); a failed interface does not prevent inspecting later ones.
- Track separate Input offsets for each report ID, including constant/vendor
  fields. Output and Feature reports do not consume Input bits.
- Support local usages/ranges, extended usages, nested collections, global
  Push/Pop, sparse buttons, and packed signed or unsigned 1-16-bit relative axes.
- Ignore non-mouse collections, unknown IDs, and short reports without releasing
  held buttons. Preserve buttons when motion and buttons use separate report IDs.
- Deliver X/Y without 8-bit truncation and buttons 1-8 in the existing byte.
  Existing application constants name only the first three buttons. Wheel/pan
  fields are accounted for but are not exposed by the current MouseState API.

## Limits And Validation

The integrated host remains BCM2835 DWC2 on `arm32/rpi1b+`, with up to eight HID
endpoints (also limited by available hardware channels), 16 USB devices, eight
ports per hub, and the existing three-level enumeration-depth bound. Interrupt
packets are limited to 64 bytes, configurations and report descriptors to 512
bytes, and report layouts to 16 IDs. Collection and global stacks are bounded
to 16 and 8 respectively, with 64 local usage entries/ranges per Main item.
Only the default configuration's alternate setting zero and one interrupt-IN
endpoint per HID interface are used. Absolute tablets, report-only keyboards,
HID delimiter alternatives, long items, and vendor-specific pairing/HID++/DJ
protocols are not implemented. Oversized/malformed layouts fail safely, with
boot fallback only where the interface advertises and accepts it.

The xHCI implementation supports root-attached low/full/high-speed USB2 mice,
four devices and eight endpoints, including the retained i686 USB boot driver.
BOOT2 packs DMA buffers by alignment to retain the original stack reserve.
Command, storage and interrupt transfers share an event ring without consuming
each other's completions. Native xHCI disconnect/reconnect polling is included.
USB hubs, SuperSpeed HID, xHCI keyboard delivery, and UHCI/OHCI/EHCI HID input
are not implemented. PS/2 remains available as before. Plug the receiver into
a root port routed to xHCI rather than an external hub for this version.

Run `sh tests/usb_hid_test.sh` from a Linux environment. It tests the production
parser, interface negotiation, input delivery, and mocked DWC2 DMA completions
under ASan/UBSan, then compile-checks both modules for ARM when clang is present.
The receiver fixture is synthetic and exercises common Logitech-style packed
reports; it is not a descriptor captured from an M187. No physical M187 or USB
controller testing is asserted. Actual receiver compatibility still requires
testing its descriptor and transfers on supported hardware.

`tests/xhci_hid_test.sh` exercises the xHCI command/transfer event dispatcher,
ring wrap, completion validation and safe teardown, and links both native
driver formats. `tests/usb_mouse_smoke.ps1` boots SDOS with a QEMU USB mouse
and checks cursor movement and a window-launch click without PS/2 mouse input.
Use `-Arch i686` or `-Arch x86_64`, optionally `-UsbBoot` for shared USB storage.
`-Arch arm32` tests the Pi-target DWC2 host through an emulated hub; `-Hotplug`
also tests unplug/replug. Movement, button clicks and reconnect passed on both
x86 architectures (IDE and USB boot) and the QEMU Pi model. Pi uses TASKMGR as
the click target because that board has no RTC for CLOCK. This does not replace
testing an actual M187 receiver or physical USB controller.

Parsing follows the USB-IF HID 1.11 report format:
https://www.usb.org/sites/default/files/hid1_11.pdf
