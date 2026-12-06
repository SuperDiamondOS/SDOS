#ifndef SDOS_MEDIA_VIEWER_H
#define SDOS_MEDIA_VIEWER_H

#include "../../../LIBS/KERNEL.LIB/user_api.h"
#include "../BROWSER.BIN/image_lib.h"
#include "../../../LIBS/MEDIA/VIDEO/MP4.LIB/video_lib.h"
#include "../../../LIBS/MEDIA/IMAGE/JPG.LIB/palette.h"

#define MV_IMAGE_LIMIT (16U * 1024U * 1024U)
#define MV_METADATA_LIMIT (32U * 1024U * 1024U)
#define MV_PACKET_LIMIT (4U * 1024U * 1024U)
#define MV_SAMPLE_LIMIT 1000000U

enum MvKind { MV_UNKNOWN, MV_PNG, MV_JPG, MV_WEBP, MV_MOVIE };
enum MvState { MV_ERROR, MV_IMAGE, MV_SCANNING, MV_PLAYING, MV_PAUSED, MV_ENDED, MV_LOADING };
struct MediaViewer;
struct MvOpenOptions {
    u32 width, height;
    void (*progress)(const struct MediaViewer*, void*);
    void* context;
};
struct MediaViewer {
    const struct KernelApi* api;
    char path[512];
    const char* message;
    enum MvState state;
    enum MvKind kind;
    usize file_size;
    struct BrowserBitmap bitmap;
    int image_lib, mp4_lib, h264_lib;
    sdos_image_destroy_fn image_destroy;
    const struct Mp4StreamApi* mp4;
    void* index;
    void* decoder;
    void* (*decoder_create)(const struct KernelApi*);
    int (*decode)(void*, const u8*, usize, struct H264DecodedFrame*);
    void (*decoder_destroy)(void*);
    int (*annexb)(const u8*, usize, u8, u8*, usize, usize*);
    struct Mp4VideoInfo video;
    u32 scan, boxes, input_frame, output_frame, drain_count;
    u32 start_ms, paused_ms, frame_ticks;
    int have_moov;
    struct MvOpenOptions options;
    usize read_bytes;
    u32 read_ms, decode_ms, progress_ms, load_started_ms;
    char timing[128];
};

void mv_zero(void* p, usize n);
int mv_fail(struct MediaViewer* m, const char* reason);
int mv_path(const char* args, char* out, usize capacity);
enum MvKind mv_kind(const char* path);
void mv_fit(u32 sw, u32 sh, u32 bw, u32 bh, u32* w, u32* h);
u32 mv_milliseconds(u32 ticks, u32 scale);
int mv_read(struct MediaViewer* m, usize offset, void* data, usize size);
int mv_library(struct MediaViewer* m, const char* path, const char* symbol,
               int version, int* handle);
void mv_open(struct MediaViewer* m, const struct KernelApi* api, const char* args);
void mv_open_ex(struct MediaViewer* m, const struct KernelApi* api, const char* args,
                const struct MvOpenOptions* options);
void mv_progress(struct MediaViewer* m, const char* message, int force);
void mv_close(struct MediaViewer* m);
int mv_image_open(struct MediaViewer* m);
int mv_movie_open(struct MediaViewer* m);
int mv_movie_step(struct MediaViewer* m, u32 now);
void mv_movie_toggle(struct MediaViewer* m, u32 now);
void mv_movie_restart(struct MediaViewer* m, u32 now);
int mv_metadata_valid(const u8* data, usize size, unsigned depth);

#endif
