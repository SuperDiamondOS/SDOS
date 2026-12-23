#include "user_api.h"

#define SB_BASE 0x220U
#define SB_MIXER_ADDRESS (SB_BASE + 0x04U)
#define SB_MIXER_DATA (SB_BASE + 0x05U)
#define SB_RESET (SB_BASE + 0x06U)
#define SB_READ (SB_BASE + 0x0AU)
#define SB_WRITE (SB_BASE + 0x0CU)
#define SB_READ_STATUS (SB_BASE + 0x0EU)
#define SB_DMA_BYTES 4096U
#define SB_QUEUE_SLOTS 3U

typedef signed short i16;
typedef signed int i32;

#ifndef SDOS_X86_64
static u8 g_dma_storage[SB_QUEUE_SLOTS][SB_DMA_BYTES]
    __attribute__((aligned(4096)));
static u8 (*g_dma_buffers)[SB_DMA_BYTES] = g_dma_storage;
#else
static u8 (*g_dma_buffers)[SB_DMA_BYTES];
#endif
static u16 g_queue_frames[SB_QUEUE_SLOTS];
static u8 g_queue_head;
static u8 g_queue_tail;
static u8 g_queue_count;
static int g_playing;
static u32 g_sample_rate;
static u8 g_channels;
static int g_ready;

static inline void outb(u16 port, u8 value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port) {
    u8 value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void io_delay(void) {
    outb(0x80U, 0U);
}

static int dsp_write(u8 value) {
    u32 timeout = 1000000U;
    while (timeout-- && (inb(SB_WRITE) & 0x80U)) {
        __asm__ volatile ("pause");
    }
    if (!timeout) return 0;
    outb(SB_WRITE, value);
    return 1;
}

static int dsp_read(u8* out) {
    u32 timeout = 1000000U;
    while (timeout-- && !(inb(SB_READ_STATUS) & 0x80U)) {
        __asm__ volatile ("pause");
    }
    if (!timeout) return 0;
    *out = inb(SB_READ);
    return 1;
}

static u8 mixer_read(u8 index) {
    outb(SB_MIXER_ADDRESS, index);
    return inb(SB_MIXER_DATA);
}

static void mixer_write(u8 index, u8 value) {
    outb(SB_MIXER_ADDRESS, index);
    outb(SB_MIXER_DATA, value);
}

static int reset_dsp(void) {
    u32 i;
    u8 response = 0U;
    outb(SB_RESET, 1U);
    for (i = 0U; i < 32U; i++) io_delay();
    outb(SB_RESET, 0U);
    for (i = 0U; i < 128U; i++) io_delay();
    return dsp_read(&response) && response == 0xAAU;
}

static void dma_start(u32 address, u16 bytes) {
    u16 count = (u16)(bytes - 1U);
    outb(0x0AU, 0x05U);
    outb(0x0CU, 0U);
    outb(0x0BU, 0x49U);
    outb(0x02U, (u8)(address & 0xFFU));
    outb(0x02U, (u8)((address >> 8) & 0xFFU));
    outb(0x83U, (u8)((address >> 16) & 0xFFU));
    outb(0x03U, (u8)(count & 0xFFU));
    outb(0x03U, (u8)(count >> 8));
    outb(0x0AU, 0x01U);
}

static int start_queue_head(void) {
    u16 frames;
    if (!g_queue_count || g_playing) return 1;
    frames = g_queue_frames[g_queue_head];
    if (!frames) return 0;
    dma_start((u32)(usize)g_dma_buffers[g_queue_head], frames);
    if (!dsp_write(0x41U) ||
        !dsp_write((u8)(g_sample_rate >> 8)) ||
        !dsp_write((u8)g_sample_rate) ||
        !dsp_write(0xC0U) || !dsp_write(0x00U) ||
        !dsp_write((u8)((frames - 1U) & 0xFFU)) ||
        !dsp_write((u8)((frames - 1U) >> 8))) {
        return 0;
    }
    g_playing = 1;
    return 1;
}

static int service_queue(void) {
    if (g_playing && (mixer_read(0x82U) & 0x01U)) {
        (void)inb(SB_READ_STATUS);
        g_playing = 0;
        if (g_queue_count) {
            g_queue_frames[g_queue_head] = 0U;
            g_queue_head = (u8)((g_queue_head + 1U) % SB_QUEUE_SLOTS);
            g_queue_count--;
        }
    }
    return start_queue_head();
}

int sb16_driver_api_impl(void) {
    return 1;
}

int sb16_bind_dma_impl(void* memory, usize bytes) {
    usize address = (usize)memory;
    if (g_playing || !address || (address & 4095U) ||
        bytes < SB_QUEUE_SLOTS * SB_DMA_BYTES ||
        address > 0x01000000U - SB_QUEUE_SLOTS * SB_DMA_BYTES) return -1;
    g_dma_buffers = memory;
    return 0;
}

int sb16_probe_impl(void) {
    /* Never silently truncate a heap address when programming ISA DMA. */
    if (!g_dma_buffers || (usize)g_dma_buffers >
        0x01000000U - SB_QUEUE_SLOTS * SB_DMA_BYTES) return 0;
    g_ready = reset_dsp();
    if (g_ready) {
        mixer_write(0x22U, 0xFFU);
        mixer_write(0x04U, 0xFFU);
    }
    return g_ready;
}

int sb16_open_impl(u32 sample_rate, u8 channels, u8 bits_per_sample) {
    if (!g_ready && !sb16_probe_impl()) return -1;
    if (sample_rate < 4000U || sample_rate > 48000U ||
        (channels != 1U && channels != 2U) || bits_per_sample != 16U) {
        return -2;
    }
    g_sample_rate = sample_rate;
    g_channels = channels;
    g_queue_head = 0U;
    g_queue_tail = 0U;
    g_queue_count = 0U;
    g_playing = 0;
    if (mixer_read(0x82U) & 0x01U) (void)inb(SB_READ_STATUS);
    if (!dsp_write(0xD1U)) return -3;
    return 0;
}

int sb16_write_impl(const void* pcm, usize frame_count) {
    const i16* samples = (const i16*)pcm;
    usize frames = frame_count;
    usize i;
    u8 slot;
    u32 timeout = 300000000U;
    if (!g_ready || !samples || !frame_count || !g_sample_rate) return -1;
    if (frames > SB_DMA_BYTES) frames = SB_DMA_BYTES;
    while (g_queue_count >= SB_QUEUE_SLOTS && timeout--) {
        if (!service_queue()) return -3;
        __asm__ volatile ("pause");
    }
    if (!timeout) return -4;
    slot = g_queue_tail;
    for (i = 0U; i < frames; i++) {
        i32 sample;
        if (g_channels == 2U) {
            sample = ((i32)samples[i * 2U] + (i32)samples[i * 2U + 1U]) / 2;
        } else {
            sample = samples[i];
        }
        g_dma_buffers[slot][i] = (u8)((sample >> 8) + 128);
    }
    g_queue_frames[slot] = (u16)frames;
    g_queue_tail = (u8)((g_queue_tail + 1U) % SB_QUEUE_SLOTS);
    g_queue_count++;
    if (!service_queue()) return -3;
    return (int)frames;
}

void sb16_poll_impl(void) {
    if (g_ready && g_sample_rate) (void)service_queue();
}

usize sb16_buffered_frames_impl(void) {
    usize total = 0U;
    u8 index;
    u8 count;
    if (g_ready && g_sample_rate) (void)service_queue();
    index = g_queue_head;
    count = g_queue_count;
    while (count--) {
        total += g_queue_frames[index];
        index = (u8)((index + 1U) % SB_QUEUE_SLOTS);
    }
    return total;
}

usize sb16_writable_frames_impl(void) {
    if (!g_ready || !g_sample_rate) return 0U;
    if (!service_queue() || g_queue_count >= SB_QUEUE_SLOTS) return 0U;
    return SB_DMA_BYTES;
}

int sb16_drain_impl(void) {
    u32 timeout = 450000000U;
    while (g_queue_count && timeout--) {
        if (!service_queue()) return -1;
        __asm__ volatile ("pause");
    }
    return g_queue_count ? -2 : 0;
}

void sb16_stop_impl(void) {
    if (g_ready) {
        (void)dsp_write(0xD0U);
        (void)dsp_write(0xD3U);
    }
    g_queue_head = 0U;
    g_queue_tail = 0U;
    g_queue_count = 0U;
    g_playing = 0;
    g_sample_rate = 0U;
}

int sb16_shutdown_impl(void) {
    if (!g_ready) return 0;
    sb16_stop_impl();
    outb(0x0AU, 0x05U); /* ISA DMA channel 1 off */
    g_ready = 0;
    return reset_dsp() ? 0 : -1;
}
