#include "audio.h"
#include "fat32.h"
#include "kernel_api.h"
#include "driver_api.h"
#include "sound_tap.h"
#include "task.h"

#define AUDIO_DRIVERS_DIR "/SDOS/DRIVERS/AUDIO"
#define AUDIO_DRIVER_MAX 4U

typedef int (*audio_int_fn_t)(void);
typedef int (*audio_open_fn_t)(u32, u8, u8);
typedef int (*audio_write_fn_t)(const void*, usize);
typedef void (*audio_stop_fn_t)(void);
typedef void (*audio_poll_fn_t)(void);
typedef usize (*audio_buffered_frames_fn_t)(void);
typedef int (*audio_drain_fn_t)(void);

struct AudioDriver {
    char name[GPU_NAME_MAX];
    char path[GPU_DRIVER_PATH_MAX];
    int handle;
    int active;
    int available;
    int off;                    /* DRIVER DISABLE */
    int opened;                 /* by a program, and not stopped since */
    u32 sample_rate;
    u8 channels;
    u8 bits_per_sample;
    u8 max_channels;            /* what the hardware has: 2 stereo, 4, 6 (5.1), 8 (7.1) */
    audio_open_fn_t open;
    audio_write_fn_t write;
    audio_stop_fn_t stop;
    audio_poll_fn_t poll;
    audio_buffered_frames_fn_t buffered_frames;
    audio_drain_fn_t drain;
    audio_buffered_frames_fn_t writable_frames;
};

/* Missing in tests and kernels without the driver manager. */
extern int driver_is_disabled(const char* path) __attribute__((weak));

static struct AudioDriver g_drivers[AUDIO_DRIVER_MAX];
static usize g_driver_count;
static int g_initialized;
#ifdef __i386__
#define g_isa_window audio_isa_window_free()
#elif defined(SDOS_X86_64)
#define g_isa_window 1
#endif
static int master_volume=100;
/* A program that plays while somebody records and no device is there: recorded, not heard. */
static struct SoundFormat silent;
static int silent_open;
static u32 clock_ms(void){const struct KernelApi* api=kernel_api_get_table();return api&&api->uptime_ms?api->uptime_ms():0;}
int kernel_api_audio_capture(void* request,usize size) {
    return request&&size==sizeof(struct SoundCapture)?sound_tap_control(request,task_current(),clock_ms()):-2;
}
int kernel_api_audio_volume(int percent){if(percent<-1||percent>100)return -1;if(percent>=0)master_volume=percent;return master_volume;}

static int lower_char(int c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int equal_ci(const char* a, const char* b) {
    usize i = 0U;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (lower_char(a[i]) != lower_char(b[i])) return 0;
        i++;
    }
    return a[i] == b[i];
}

static void copy_text(char* out, const char* text, usize capacity) {
    usize i = 0U;
    if (!out || capacity == 0U) return;
    while (text && text[i] && i + 1U < capacity) {
        out[i] = text[i];
        i++;
    }
    out[i] = 0;
}

static void join_path(char* out, usize capacity, const char* dir,
                      const char* name) {
    usize i = 0U;
    usize j = 0U;
    if (!out || capacity == 0U) return;
    while (dir && dir[i] && i + 1U < capacity) {
        out[i] = dir[i];
        i++;
    }
    if (i && out[i - 1U] != '/' && i + 1U < capacity) out[i++] = '/';
    while (name && name[j] && i + 1U < capacity) out[i++] = name[j++];
    out[i] = 0;
}

static void driver_name(const char* file, char* out, usize capacity) {
    usize i = 0U;
    if (!out || capacity == 0U) return;
    while (file && file[i] && file[i] != '.' && i + 1U < capacity) {
        out[i] = file[i];
        i++;
    }
    out[i] = 0;
}

static int active_index(void) {
    usize i;
    for (i = 0U; i < g_driver_count; i++) {
        if (g_drivers[i].active) return (int)i;
    }
    return -1;
}

/* A driver with more than stereo exports int audio_channels(void), the most channels
   it can play now. Without that export it has two. Programs ask with audio_open(). */
static void ask_channels(struct AudioDriver* driver) {
    audio_int_fn_t ask = (audio_int_fn_t)kernel_api_lib_get_export(driver->handle, "audio_channels");
    int n = ask && driver->available ? ask() : 2;
    driver->max_channels = (u8)(n < 1 ? 2 : n > 8 ? 8 : n);
}

static void release_drivers(void) {
    usize i;
    for (i = 0U; i < g_driver_count; i++) {
        if (g_drivers[i].stop) g_drivers[i].stop();
        if (g_drivers[i].handle > 0) {
            (void)kernel_api_lib_close(g_drivers[i].handle);
        }
    }
    g_driver_count = 0U;
}

void kernel_api_audio_refresh(void) {
    usize index = 0U;
    struct FsDirEntry entry;
    if (g_initialized) release_drivers();
    while (g_driver_count < AUDIO_DRIVER_MAX &&
           fat32_list_dir(AUDIO_DRIVERS_DIR, index++, &entry) != 0) {
        struct AudioDriver* driver;
        audio_int_fn_t version;
        audio_int_fn_t probe;
        int handle;
        if (entry.is_directory) continue;
        driver = &g_drivers[g_driver_count];
        join_path(driver->path, sizeof(driver->path), AUDIO_DRIVERS_DIR,
                  entry.name);
        handle = kernel_api_lib_open(driver->path);
        if (handle <= 0) continue;
        version = (audio_int_fn_t)kernel_api_lib_get_export(
            handle, "audio_driver_api");
        probe = (audio_int_fn_t)kernel_api_lib_get_export(handle,
                                                           "audio_probe");
        driver->open = (audio_open_fn_t)kernel_api_lib_get_export(
            handle, "audio_open");
        driver->write = (audio_write_fn_t)kernel_api_lib_get_export(
            handle, "audio_write");
        driver->stop = (audio_stop_fn_t)kernel_api_lib_get_export(
            handle, "audio_stop");
        driver->poll = (audio_poll_fn_t)kernel_api_lib_get_export(
            handle, "audio_poll");
        driver->buffered_frames = (audio_buffered_frames_fn_t)
            kernel_api_lib_get_export(handle, "audio_buffered_frames");
        driver->drain = (audio_drain_fn_t)kernel_api_lib_get_export(
            handle, "audio_drain");
        driver->writable_frames = (audio_buffered_frames_fn_t)
            kernel_api_lib_get_export(handle, "audio_writable_frames");
#if defined(SDOS_X86_64) || defined(__i386__)
        /* ISA DMA is limited to 24-bit addresses. This identity-mapped window
           is below the native heap and outside page tables/BOOT2 USB modules. */
        if (!g_isa_window) goto no_isa_window;
        int (*bind_dma)(void*, usize) = (int (*)(void*, usize))
            kernel_api_lib_get_export(handle, "audio_bind_dma");
        if (bind_dma && bind_dma((void*)(usize)(AUDIO_ISA_WINDOW +
                         g_driver_count * 0x10000U), 0x10000U) != 0) {
            (void)kernel_api_lib_close(handle);
            continue;
        }
no_isa_window:
#endif
        if (!version || version() != 1 || !probe || !driver->open ||
            !driver->write || !driver->stop) {
            (void)kernel_api_lib_close(handle);
            continue;
        }
        driver_name(entry.name, driver->name, sizeof(driver->name));
        driver->handle = handle;
        driver->active = 0;
        driver->off = driver_is_disabled && driver_is_disabled(driver->path);
        driver->opened = 0;
        driver->available = !driver->off && probe() ? 1 : 0;
        driver->sample_rate = 0U;
        driver->channels = 0U;
        driver->bits_per_sample = 0U;
        ask_channels(driver);
        g_driver_count++;
    }
    g_initialized = 1;
    if (g_driver_count) {
        usize i;
        for (i = 0U; i < g_driver_count; i++) {
            if (g_drivers[i].available) {
                g_drivers[i].active = 1;
                break;
            }
        }
    }
}

usize kernel_api_audio_get_count(void) {
    if (!g_initialized) kernel_api_audio_refresh();
    return g_driver_count;
}

int kernel_api_audio_get_info(usize index, struct AudioInfo* out_info) {
    struct AudioDriver* driver;
    if (!out_info) return -1;
    if (!g_initialized) kernel_api_audio_refresh();
    if (index >= g_driver_count) return -1;
    driver = &g_drivers[index];
    copy_text(out_info->name, driver->name, sizeof(out_info->name));
    copy_text(out_info->driver_path, driver->path,
              sizeof(out_info->driver_path));
    out_info->active = driver->active;
    out_info->available = driver->available;
    out_info->is_builtin = 0;
    out_info->sample_rate = driver->sample_rate;
    out_info->channels = driver->channels;
    out_info->bits_per_sample = driver->bits_per_sample;
    return 0;
}

int kernel_api_audio_set_active(const char* name) {
    usize i;
    if (!g_initialized) kernel_api_audio_refresh();
    for (i = 0U; i < g_driver_count; i++) {
        if (equal_ci(name, g_drivers[i].name) ||
            equal_ci(name, g_drivers[i].path)) {
            usize j;
            if (!g_drivers[i].available) return -2;
            for (j = 0U; j < g_driver_count; j++) {if(g_drivers[j].active&&j!=i&&g_drivers[j].stop)g_drivers[j].stop();g_drivers[j].active = 0;}
            g_drivers[i].active = 1;
            return 0;
        }
    }
    return -1;
}

int kernel_api_audio_open(u32 sample_rate, u8 channels,
                          u8 bits_per_sample) {
    int index;
    int result;
    if (!g_initialized) kernel_api_audio_refresh();
    index = active_index();
    if (index < 0) {
        if (!sound_tap_on(clock_ms()) || sample_rate < 4000U || sample_rate > 192000U || !channels ||
            channels > 8U || (bits_per_sample != 8U && bits_per_sample != 16U)) return -1;
        silent = (struct SoundFormat){sample_rate, channels, bits_per_sample};
        silent_open = 1;
        return 0;
    }
    if (channels > 2U && channels > g_drivers[index].max_channels) return -2;
    result = g_drivers[index].open(sample_rate, channels, bits_per_sample);
    if (result == 0) {
        g_drivers[index].sample_rate = sample_rate;
        g_drivers[index].channels = channels;
        g_drivers[index].bits_per_sample = bits_per_sample;
        g_drivers[index].opened = 1;
    }
    return result;
}

/* Disabled while a program plays: it goes on with what it opened. */
static int silent_ready(void) {
    for (usize i = 0U; i < g_driver_count && !silent_open; i++)
        if (g_drivers[i].off && g_drivers[i].opened) {
            silent = (struct SoundFormat){g_drivers[i].sample_rate, g_drivers[i].channels, g_drivers[i].bits_per_sample};
            silent_open = 1;
        }
    return silent_open && sound_tap_on(clock_ms());
}
static usize silent_queued(void) {
    return (usize)(sound_tap_ahead(clock_ms()) / 48U) * silent.rate / 1000U;
}
static int device_write(struct AudioDriver* d, const void* pcm, usize frame_count) {
    if(master_volume==100)return d->write(pcm, frame_count);
    if((d->bits_per_sample!=8&&d->bits_per_sample!=16)||!d->channels||d->channels>8)return -1;
    /* Per-call storage: no shared scratch buffer when writers yield in a driver. */
    u16 samples[512];usize done=0,bytes=d->channels*(d->bits_per_sample/8);
    while(done<frame_count){usize n=frame_count-done;if(n>sizeof(samples)/bytes)n=sizeof(samples)/bytes;
        const u8* input=(const u8*)pcm+done*bytes;int gain=master_volume;
        if(d->bits_per_sample==16){for(usize j=0;j<n*d->channels;j++){
            int v=(short)((unsigned)input[j*2]|((unsigned)input[j*2+1]<<8));samples[j]=(u16)(short)(v*gain/100);}}
        else{u8* out=(u8*)samples;for(usize j=0;j<n*d->channels;j++)out[j]=(u8)(((int)input[j]-128)*gain/100+128);}
        int rc=d->write(samples,n);if(rc<0)return rc;done+=n; /* drivers return how many they took */
    }return (int)frame_count;
}
usize kernel_api_audio_frame_bytes(void) {
    int index = active_index();
    usize bytes = index >= 0 ? (usize)g_drivers[index].channels * (g_drivers[index].bits_per_sample / 8U)
                : silent_ready() ? (usize)silent.channels * (silent.bits / 8U) : 0U;
    return bytes ? bytes : 4U;
}
int kernel_api_audio_write(const void* pcm, usize frame_count) {
    int index = active_index();
    if (!pcm) return -1;
    if (index < 0) {
        if (!silent_ready()) return -1;
        if (silent_queued() >= 4U * silent.rate) return 0;
        sound_tap_write(&silent, pcm, frame_count, TAP_NEXT, clock_ms());
        return (int)frame_count;
    }
    struct AudioDriver* d = &g_drivers[index];
    if (!d->write) return -1;
    int done = device_write(d, pcm, frame_count);
    if (done > 0 && sound_tap_on(clock_ms())) {
        struct SoundFormat format = {d->sample_rate, d->channels, d->bits_per_sample};
        usize queued = d->buffered_frames ? d->buffered_frames() : TAP_NEXT;
        sound_tap_write(&format, pcm, (usize)done, queued, clock_ms());
    }
    return done;
}

void kernel_api_audio_stop(void) {
    int index = active_index();
    if (index >= 0 && g_drivers[index].stop) g_drivers[index].stop();
    for (usize i = 0U; i < g_driver_count; i++) g_drivers[i].opened = 0;
    sound_tap_stop(silent_open == 2, clock_ms());
    silent_open = 0;
}

void kernel_api_audio_poll(void) {
    int index = active_index();
    if (index >= 0 && g_drivers[index].poll) g_drivers[index].poll();
}

usize kernel_api_audio_buffered_frames(void) {
    int index = active_index();
    if (index < 0 && silent_ready()) return silent_queued();
    if (index < 0 || !g_drivers[index].buffered_frames) return 0U;
    return g_drivers[index].buffered_frames();
}

usize kernel_api_audio_writable_frames(void) {
    int index = active_index();
    if (index < 0) {
        if (silent_ready()) {
            usize queued = silent_queued(), most = silent.rate / 4U;
            return queued < most ? most - queued : 0U;
        }
        if (silent_open) return 2048U;
        /* Disabled while a program plays: it writes, is told that this failed,
           and its sounds pass by. Waiting for room it would stop at this place. */
        for (usize i = 0U; i < g_driver_count; i++) if (g_drivers[i].off && g_drivers[i].opened) return 2048U;
        return 0U;
    }
    if (g_drivers[index].writable_frames) return g_drivers[index].writable_frames();
    /* Legacy drivers have small queues. Never try to fill them for seconds. */
    usize queued = kernel_api_audio_buffered_frames();
    return queued < 2048U ? 2048U - queued : 0U;
}

int kernel_api_audio_drain(void) {
    int index = active_index();
    if (index < 0) {
        if (!silent_ready()) return -1;
        silent_open = 2;                /* all of it is to be heard: the stop that follows drops nothing */
        return 0;
    }
    if (!g_drivers[index].drain) return 0;
    return g_drivers[index].drain();
}

static struct AudioDriver* driver_at(const char* path) {
    for (usize i = 0U; i < g_driver_count; i++)
        if (g_drivers[i].handle > 0 && equal_ci(path, g_drivers[i].path)) return &g_drivers[i];
    return 0;
}

int audio_has_driver(const char* path) { return driver_at(path) != 0; }

static int start_again(struct AudioDriver* driver) {
    audio_int_fn_t probe = (audio_int_fn_t)kernel_api_lib_get_export(driver->handle, "audio_probe");
    driver->available = probe && probe() ? 1 : 0;
    ask_channels(driver);
    if (!driver->available) { driver->opened = 0; return DRIVER_NOT_STARTED; }
    if (active_index() < 0) driver->active = 1;
    if (silent_open && !driver->opened) {
        driver->sample_rate = silent.rate;
        driver->channels = silent.channels;
        driver->bits_per_sample = silent.bits;
        driver->opened = 1;
    }
    silent_open = 0;
    /* A program still plays: with the same settings again. */
    if (driver->opened && driver->open(driver->sample_rate, driver->channels, driver->bits_per_sample) != 0)
        driver->opened = 0;
    return 0;
}

int audio_reset_driver(const char* path, int (*shutdown)(void)) {
    struct AudioDriver* driver = driver_at(path);
    if (!driver) return DRIVER_NOT_LOADED;
    driver->stop();
    (void)shutdown();
    return start_again(driver);
}

int audio_switch_driver(const char* path, int (*shutdown)(void), int disable) {
    struct AudioDriver* driver = driver_at(path);
    if (!driver) return DRIVER_NOT_LOADED;
    driver->off = disable;
    if (!disable) return start_again(driver);
    if (driver->available) { driver->stop(); (void)shutdown(); }
    driver->active = driver->available = 0;
    return 0;
}
