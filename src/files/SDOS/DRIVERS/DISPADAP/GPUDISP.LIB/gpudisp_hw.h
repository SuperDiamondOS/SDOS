#ifndef SDOS_GPUDISP_HW_H
#define SDOS_GPUDISP_HW_H
#if !defined(__i386__) && !defined(__x86_64__)
#error GPUDISP is an x86 PCI/MMIO driver
#endif

typedef __UINTPTR_TYPE__ GpuAddress;
/* A host test supplies these primitives without executing privileged I/O. */
#ifndef GPUDISP_TEST
static inline GpuAddress gpu_lock(void) {
    GpuAddress flags;
    __asm__ volatile("pushf; pop %0; cli" : "=r"(flags) :: "memory");
    return flags;
}
static inline void gpu_unlock(GpuAddress flags) {
    __asm__ volatile("push %0; popf" :: "r"(flags) : "memory", "cc");
}
static inline void gpu_out32(unsigned short port, unsigned int value) {
    __asm__ volatile("outl %0,%1" :: "a"(value), "Nd"(port));
}
static inline unsigned int gpu_pci_read(unsigned int bdf, unsigned int reg) {
    unsigned int value;
    GpuAddress flags = gpu_lock();
    gpu_out32(0xcf8, 0x80000000U | (bdf << 8) | (reg & 0xfcU));
    __asm__ volatile("inl %1,%0" : "=a"(value) : "Nd"((unsigned short)0xcfc));
    gpu_unlock(flags);
    return value;
}
static inline void gpu_pci_write(unsigned int bdf, unsigned int reg, unsigned int value) {
    GpuAddress flags = gpu_lock();
    gpu_out32(0xcf8, 0x80000000U | (bdf << 8) | (reg & 0xfcU));
    gpu_out32(0xcfc, value);
    gpu_unlock(flags);
}
static inline void gpu_pci_command(unsigned int bdf, unsigned short value) {
    GpuAddress flags = gpu_lock();
    gpu_out32(0xcf8, 0x80000000U | (bdf << 8) | 4U);
    /* Word access must not acknowledge the adjacent PCI status W1C bits. */
    __asm__ volatile("outw %0,%1" :: "a"(value), "Nd"((unsigned short)0xcfc));
    gpu_unlock(flags);
}
static inline volatile unsigned char *gpu_map(unsigned int address, unsigned int bytes) {
    (void)bytes;
    /* SDOS x86 kernels identity-map the low 4 GiB; reject higher BARs. */
    return (volatile unsigned char *)(GpuAddress)address;
}
static inline unsigned char gpu_read8(volatile unsigned char *base, unsigned int off) {
    return base[off];
}
static inline void gpu_write8(volatile unsigned char *base, unsigned int off, unsigned char v) {
    base[off] = v;
}
static inline unsigned short gpu_read16(volatile unsigned char *base, unsigned int off) {
    return *(volatile unsigned short *)(base + off);
}
static inline void gpu_write16(volatile unsigned char *base, unsigned int off, unsigned short v) {
    *(volatile unsigned short *)(base + off) = v;
}
static inline unsigned int gpu_read32(volatile unsigned char *base, unsigned int off) {
    return *(volatile unsigned int *)(base + off);
}
static inline void gpu_write32(volatile unsigned char *base, unsigned int off, unsigned int v) {
    *(volatile unsigned int *)(base + off) = v;
}
#endif
#endif
