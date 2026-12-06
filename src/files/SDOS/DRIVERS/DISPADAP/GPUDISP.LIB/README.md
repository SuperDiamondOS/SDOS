# GPU connector aggregation

GPUDISP is installed in `/SDOS/DRIVERS/DISPADAP/GPUDISP.LIB`. It is a connector
aggregator, not a replacement for the existing primary display adapter.
At first use it loads GPU libraries from `/SDOS/DRIVERS/GPU/`, resolving the
optional `gpu_ports_api` and `gpu_ports_init` exports. Rendering-only libraries
are ignored. Connector libraries and their host callbacks have kernel lifetime.

The native i686/x86_64 ABI is in `gpudisp.h`. Providers own their hardware,
EDID, connection sensing, modesetting and dirty-region scanout. They must not
reset another adapter or touch the primary output. A provider's connector key
must survive unplug/replug; the aggregator namespaces keys between providers.

`refresh` polls providers without repeatedly reopening files. A failed provider
marks its own outputs disconnected, without hiding other GPUs. Existing IDs
remain stable. The compositor polls once per second, disables unplugged outputs,
grows its private canvas for a newly connected output, and keeps application
surface pointers valid. It also recovers off-screen windows after an unplug.
Changing the configured layout/mode is still a text-mode operation.

Current connector backends:
- `GPU/QEMUDISP.LIB`: independent QEMU secondary-vga PCI outputs.
- `GPU/INTEL.LIB`: board-gated Lenovo G510 Haswell DDI-B HDMI.

The ABI allows other GPU drivers to export their own HDMI/DP connectors; it
does not imply that every GPU or connector is already supported.
