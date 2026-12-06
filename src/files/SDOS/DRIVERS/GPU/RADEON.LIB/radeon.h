#ifndef SDOS_RADEON_H
#define SDOS_RADEON_H
/* Driver ABI 2: probe 0=absent, 1=detected only, 2=rendering ready.
   No rendering callbacks may be called until probe returns 2. */
struct RadeonInfo {
    unsigned version, found, supported_chip, rendering_ready;
    unsigned bus, slot, function, vendor_device, subsystem, revision;
    unsigned command, bars[6], rom, power_state, pcie_link;
};
typedef unsigned (*RadeonPciRead)(unsigned bus,unsigned slot,unsigned function,unsigned reg);
int radeon_inspect(struct RadeonInfo* out,unsigned size,RadeonPciRead read);
int radeon_query(struct RadeonInfo* out,unsigned size);
#define RADEON_HW_REG_COUNT 19
struct RadeonHwReport {
    unsigned version;
    int error;
    char stage[96];
    struct RadeonInfo pci;
    unsigned mmio_base,aperture_base,aperture_bytes,vram_mb;
    unsigned registers[RADEON_HW_REG_COUNT];
    unsigned submissions,filled_bytes,copied_bytes,fence,rptr,wptr,shutdown_safe;
    unsigned cp_submissions,shader_dispatches,cp_fence,cp_rptr,cp_wptr;
};
struct KernelApi;
struct SdGlDevice;
int radeon_hw_query(struct RadeonHwReport*,unsigned size);
int radeon_hw_open(const struct KernelApi*,unsigned width,unsigned height,struct SdGlDevice*,struct RadeonHwReport*,unsigned size);
int radeon_hw_status(struct RadeonHwReport*,unsigned size);
int radeon_hw_test(const struct KernelApi*,struct RadeonHwReport*,unsigned size);
int radeon_shader_open(const struct KernelApi*,unsigned,unsigned,struct SdGlDevice*,struct RadeonHwReport*,unsigned);
int radeon_shader_test(const struct KernelApi*,struct RadeonHwReport*,unsigned);
#endif
