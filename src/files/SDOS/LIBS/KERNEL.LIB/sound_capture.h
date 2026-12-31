#ifndef SDOS_SOUND_CAPTURE_H
#define SDOS_SOUND_CAPTURE_H
#include "user_api.h"
/* desktop_control(DESK_SOUND, &request, sizeof(request)): the sound that programs play, as 48000 Hz
   stereo with 16 bits, before the volume setting. Needs the same right as DESK_CAPTURE.
   size and version must be sizeof(request) and 1.
   START begins now (and anew for the same program); one program at a time.
   READ copies up to frames samples (one for each side) to samples and says in frames how many. They
   follow each other without a gap from START on, up to now by the clock of uptime_ms: silence where
   nothing played. Read at least every four seconds, or something is lost (lost counts it); after 30
   seconds without a READ the recording ends by itself.
   While it runs, programs can play although no sound device is there or it is disabled: they are
   recorded, but not heard.
   Return 0, -1 not possible (no memory, no START), -2 malformed, -3 another program records. */
#define DESK_SOUND 35U
#define SOUND_CAPTURE_VERSION 1U
#define SOUND_CAPTURE_RATE 48000U
#define SOUND_CAPTURE_START 1U
#define SOUND_CAPTURE_READ 2U
#define SOUND_CAPTURE_STOP 3U
struct SoundCapture {
    u32 size, version, operation, frames;
    short* samples;
    u32 lost;
};
#endif
