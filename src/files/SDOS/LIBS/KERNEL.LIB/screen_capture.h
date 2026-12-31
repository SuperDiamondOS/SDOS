#ifndef SDOS_SCREEN_CAPTURE_H
#define SDOS_SCREEN_CAPTURE_H
#include "user_api.h"

#define DESK_CAPTURE 12U
#define SCREEN_CAPTURE_VERSION 1U
#define SCREEN_CAPTURE_MAX_WIDTH 1280U
#define SCREEN_CAPTURE_MAX_HEIGHT 1024U
#define SCREEN_CAPTURE_TRUE_COLOR 2U
#define SCREEN_CAPTURE_TRUE_MAX_WIDTH 1920U
#define SCREEN_CAPTURE_TRUE_MAX_HEIGHT 1088U
/* desktop_control(DESK_CAPTURE, &request, sizeof(request)).
   size/version/flags must be sizeof(request)/1/0. pixels=NULL queries only.
   Otherwise width/height must fit the source and the limits above; stride >=
   width, capacity >= stride*height. Nearest-neighbor indexed8 output; row
   padding is untouched. palette is 256 RGB888 triplets, not VGA DAC units.
   Source is the completed virtual desktop (software cursor included), or the
   media-wait overlay while displayed. No unmanaged/text-mode fallback.
   timestamp_ms is the sampling time on the uptime_ms clock, not frame age.
   Return 0 success, -1 no completed/available desktop, -2 malformed request.
   Capture does not compose, present, poll input, change focus, or retain any
   caller pointer. Source dimensions can change between calls.
   With version 2 (SCREEN_CAPTURE_TRUE_COLOR) the pixels are u32 values 0x00RRGGBB
   in their exact colours, at most 1920x1088 of them; stride and capacity count
   bytes there too and stride must be a multiple of 4. */
struct ScreenCapture {
    u32 size, version, flags, width, height, stride, capacity;
    u8* pixels;
    u32 source_width, source_height, timestamp_ms;
    u8 palette[768];
};
#endif
