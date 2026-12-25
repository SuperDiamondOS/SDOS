/* OpenAL 1.1 for SDOS: a software mixer for one device and one context.
   Everything of AL 1.0/1.1 that LWJGL looks up is here; there is no capture and
   no EFX. sdal_mix() makes the sound; the platform calls it from its own thread
   (sdal.h), so this file also runs in tests on another system. */
#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "sdal.h"

enum { MAX_SOURCES = 256, QUEUE_STEP = 16 };
enum {
    AL_SOURCE_DISTANCE_MODEL = 0x200, AL_SOURCE_RELATIVE = 0x202, AL_CONE_INNER_ANGLE = 0x1001, AL_CONE_OUTER_ANGLE, AL_PITCH, AL_POSITION, AL_DIRECTION, AL_VELOCITY, AL_LOOPING,
    AL_BUFFER = 0x1009, AL_GAIN = 0x100A, AL_MIN_GAIN = 0x100D, AL_MAX_GAIN, AL_ORIENTATION, AL_SOURCE_STATE,
    AL_INITIAL, AL_PLAYING, AL_PAUSED, AL_STOPPED, AL_BUFFERS_QUEUED, AL_BUFFERS_PROCESSED,
    AL_REFERENCE_DISTANCE = 0x1020, AL_ROLLOFF_FACTOR, AL_CONE_OUTER_GAIN, AL_MAX_DISTANCE, AL_SEC_OFFSET, AL_SAMPLE_OFFSET, AL_BYTE_OFFSET, AL_SOURCE_TYPE,
    AL_STATIC = 0x1028, AL_STREAMING, AL_UNDETERMINED = 0x1030,
    AL_FORMAT_MONO8 = 0x1100, AL_FORMAT_MONO16, AL_FORMAT_STEREO8, AL_FORMAT_STEREO16,
    AL_FREQUENCY = 0x2001, AL_BITS, AL_CHANNELS, AL_SIZE,
    AL_INVALID_NAME = 0xA001, AL_INVALID_ENUM, AL_INVALID_VALUE, AL_INVALID_OPERATION, AL_OUT_OF_MEMORY,
    AL_VENDOR = 0xB001, AL_VERSION, AL_RENDERER, AL_EXTENSIONS,
    AL_DOPPLER_FACTOR = 0xC000, AL_DOPPLER_VELOCITY, AL_SPEED_OF_SOUND = 0xC003,
    AL_DISTANCE_MODEL = 0xD000, AL_INVERSE_DISTANCE, AL_INVERSE_DISTANCE_CLAMPED, AL_LINEAR_DISTANCE, AL_LINEAR_DISTANCE_CLAMPED, AL_EXPONENT_DISTANCE, AL_EXPONENT_DISTANCE_CLAMPED,
    ALC_MAJOR_VERSION = 0x1000, ALC_MINOR_VERSION, ALC_ATTRIBUTES_SIZE, ALC_ALL_ATTRIBUTES, ALC_DEFAULT_DEVICE_SPECIFIER, ALC_DEVICE_SPECIFIER, ALC_EXTENSIONS,
    ALC_FREQUENCY = 0x1007, ALC_REFRESH, ALC_SYNC, ALC_MONO_SOURCES = 0x1010, ALC_STEREO_SOURCES,
    ALC_DEFAULT_ALL_DEVICES_SPECIFIER = 0x1012, ALC_ALL_DEVICES_SPECIFIER,
    ALC_INVALID_DEVICE = 0xA001, ALC_INVALID_CONTEXT, ALC_INVALID_ENUM, ALC_INVALID_VALUE
};

struct buffer { int used, freq, bits, channels, bytes, frames, users; short* pcm; };
struct source {
    int used, state, relative, looping, type, model;
    float pos[3], dir[3], vel[3], gain, min_gain, max_gain, pitch, ref, rolloff, max_dist, inner, outer, outer_gain;
    unsigned* queue; int queued, room, current;   /* current: index in the queue; those before it are processed */
    double at;                                    /* frame in the current buffer */
    float level[8]; int fresh;                    /* the volumes the last mix ended with */
};
static struct buffer* buffers; static int buffer_room;    /* name = index + 1 */
static struct source sources[MAX_SOURCES];
static struct { float pos[3], vel[3], orient[6], gain; } listener;
static float doppler_factor, doppler_velocity, speed; static int common_model, own_models; /* own_models: each source has its distance model */
static int al_error, alc_error, suspended, is_open, has_context, current;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int device_object, context_object; static int speakers = 2;

#define API __attribute__((visibility("default")))
#define LOCK pthread_mutex_lock(&lock)
#define UNLOCK pthread_mutex_unlock(&lock)
static void fail(int e) { if (!al_error) al_error = e; }
static struct source* src(unsigned n) { if (n && n <= MAX_SOURCES && sources[n - 1].used) return &sources[n - 1]; fail(AL_INVALID_NAME); return 0; }
static struct buffer* buf(unsigned n) { if (n && n <= (unsigned)buffer_room && buffers[n - 1].used) return &buffers[n - 1]; fail(AL_INVALID_NAME); return 0; }

/* ---- mixing -------------------------------------------------------------------- */
static float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float unit(float* v) { float l = sqrtf(dot(v, v)); if (l > 0) for (int i = 0; i < 3; i++) v[i] /= l; return l; }

static int is_model(int m) { return !m || (m >= AL_INVERSE_DISTANCE && m <= AL_EXPONENT_DISTANCE_CLAMPED); }
static float distance_gain(const struct source* s, float d) {
    int model = own_models ? s->model : common_model;
    float r = s->ref, m = s->max_dist, f = s->rolloff, g = 1;
    if (model == AL_INVERSE_DISTANCE_CLAMPED || model == AL_LINEAR_DISTANCE_CLAMPED || model == AL_EXPONENT_DISTANCE_CLAMPED) { if (m < r) return 1; d = clampf(d, r, m); }
    switch (model) {
    case AL_INVERSE_DISTANCE: case AL_INVERSE_DISTANCE_CLAMPED: { float q = r + f * (d - r); if (r > 0 && q > 0) g = r / q; break; }
    case AL_LINEAR_DISTANCE: case AL_LINEAR_DISTANCE_CLAMPED: if (d > m) d = m; if (m != r) g = 1 - f * (d - r) / (m - r); break;
    case AL_EXPONENT_DISTANCE: case AL_EXPONENT_DISTANCE_CLAMPED: if (r > 0 && d > 0) g = powf(d / r, -f); break;
    }
    return g < 0 ? 0 : g;
}
/* ---- more than two speakers ---- */
/* Where they stand, in degrees to the right of the front, once round the listener; their number in the sound. */
static const struct ring { int n; struct { float angle; int out; } at[7]; } rings[3] = {
    {4, {{-135, 2}, {-45, 0}, {45, 1}, {135, 3}}},
    {5, {{-110, 4}, {-30, 0}, {0, 2}, {30, 1}, {110, 5}}},
    {7, {{-150, 4}, {-90, 6}, {-30, 0}, {0, 2}, {30, 1}, {90, 7}, {150, 5}}},
};
void sdal_speakers(int n) { speakers = n == 4 || n == 6 || n == 8 ? n : 2; }
/* x: to the right, z: to the front. The two speakers beside the sound share it; one above, below or
   very near comes from all of them. The power is the same everywhere. The bass speaker gets nothing. */
static void surround(float x, float z, float gain, float* level) {
    const struct ring* r = &rings[speakers / 2 - 2]; float flat = x * x + z * z; if (flat > 1) flat = 1;
    float even = (1 - flat) / (float)r->n, angle = flat > 0 ? atan2f(x, z) * 57.2957795f : 0;
    for (int i = 0; i < r->n; i++) level[r->at[i].out] = even;
    for (int i = 0; i < r->n; i++) {
        int k = (i + 1) % r->n; float width = r->at[k].angle - r->at[i].angle, in = angle - r->at[i].angle;
        if (width <= 0) width += 360;
        if (in < 0) in += 360;
        if (in > width) continue;
        float s = sinf(in / width * 1.57079633f); s *= s;
        level[r->at[k].out] += flat * s; level[r->at[i].out] += flat * (1 - s); break;
    }
    for (int i = 0; i < speakers; i++) level[i] = gain * sqrtf(level[i]);
}
/* Volumes of the speakers and the speed-up by movement (mono sources only). */
static void place(const struct source* s, int channels, float* level, float* shift) {
    float gain = s->gain, *left = level, *right = level + 1; *shift = 1; for (int i = 0; i < speakers; i++) level[i] = 0;
    if (channels == 2) { gain = clampf(gain, s->min_gain, s->max_gain) * listener.gain; *left = *right = gain; return; }
    float to[3], at[3] = {listener.orient[0], listener.orient[1], listener.orient[2]}, up[3] = {listener.orient[3], listener.orient[4], listener.orient[5]}, side[3];
    for (int i = 0; i < 3; i++) to[i] = s->pos[i] - (s->relative ? 0 : listener.pos[i]);
    float d = unit(to);
    gain *= distance_gain(s, d);
    float dir[3] = {s->dir[0], s->dir[1], s->dir[2]};
    if (s->inner < 360 && unit(dir) > 0 && d > 0) {
        float a = 2 * acosf(clampf(-dot(dir, to), -1, 1)) * 57.2957795f;
        if (a >= s->outer) gain *= s->outer_gain;
        else if (a > s->inner) gain *= 1 + (s->outer_gain - 1) * (a - s->inner) / (s->outer - s->inner);
    }
    gain = clampf(gain, s->min_gain, s->max_gain) * listener.gain;
    float x, z;
    if (s->relative) { x = to[0]; z = -to[2]; }
    else { unit(at); unit(up); side[0] = at[1] * up[2] - at[2] * up[1]; side[1] = at[2] * up[0] - at[0] * up[2]; side[2] = at[0] * up[1] - at[1] * up[0]; unit(side); x = dot(to, side); z = dot(to, at); }
    if (speakers > 2) surround(d > 0 ? x : 0, d > 0 ? z : 0, gain, level);
    else {
    /* Equal power, but a sound right beside one ear is still heard by the other. */
    x = d > 0 ? clampf(x, -1, 1) * .9f : 0;
    *left = gain * sqrtf((1 - x) * .5f) * 1.41421356f; *right = gain * sqrtf((1 + x) * .5f) * 1.41421356f;
    if (*left > gain * 1.2f) *left = gain * 1.2f;
    if (*right > gain * 1.2f) *right = gain * 1.2f;
    }
    float c = speed * doppler_velocity;
    if (doppler_factor > 0 && c > 0 && d > 0) {
        float limit = c / doppler_factor * .99f, vl = s->relative ? 0 : dot(to, listener.vel), vs = dot(to, s->vel);
        *shift = clampf((c + doppler_factor * clampf(vl, -limit, limit)) / (c + doppler_factor * clampf(vs, -limit, limit)), .01f, 100);
    }
}
static short sample(const struct source* s, int which, int frame, int ch) { /* the frame may lie in the next buffer */
    const struct buffer* b = &buffers[s->queue[which] - 1];
    if (frame < b->frames) return b->pcm[frame * b->channels + (b->channels == 2 ? ch : 0)];
    int next = which + 1;
    if (next >= s->queued) { if (!s->looping) return 0; next = 0; }
    const struct buffer* n = s->queue[next] ? &buffers[s->queue[next] - 1] : 0;
    return n && n->frames ? n->pcm[n->channels == 2 ? ch : 0] : 0;
}
static void finish(struct source* s) { s->state = AL_STOPPED; s->current = s->queued; s->at = 0; }
static void mix_source(struct source* s, float* out, int frames) {
    int done = 0, idle = 0;
    while (done < frames && s->state == AL_PLAYING) {
        if (s->current >= s->queued) { if (!s->looping || !s->queued) { finish(s); break; } s->current = 0; }
        const struct buffer* b = s->queue[s->current] ? &buffers[s->queue[s->current] - 1] : 0;
        if (!b || s->at >= b->frames) {
            s->at -= b ? b->frames : s->at; s->current++;
            if (++idle > s->queued + 1) { finish(s); break; } /* only empty buffers */
            continue;
        }
        float level[8], change[8], shift; place(s, b->channels, level, &shift);
        double step = (double)b->freq / SDAL_RATE * s->pitch * shift; if (step < 1e-6) step = 1e-6; if (step > 64) step = 64;
        if (s->fresh) { memcpy(s->level, level, sizeof(float) * (size_t)speakers); s->fresh = 0; }
        int n = frames - done, left = (int)ceil((b->frames - s->at) / step); if (left < 1) left = 1; if (n > left) n = left;
        for (int k = 0; k < speakers; k++) change[k] = (level[k] - s->level[k]) / (float)n; /* A changed volume is reached step by step: no clicks. */
        for (int i = 0; i < n; i++) {
            int f = (int)s->at; if (f >= b->frames) f = b->frames - 1;
            float t = (float)(s->at - f), a = sample(s, s->current, f, 0), c = b->channels == 2 ? sample(s, s->current, f, 1) : a;
            a += (sample(s, s->current, f + 1, 0) - a) * t; c = b->channels == 2 ? c + (sample(s, s->current, f + 1, 1) - c) * t : a;
            float* o = out + speakers * (done + i); s->at += step;
            o[0] += a * (s->level[0] += change[0]); o[1] += c * (s->level[1] += change[1]);
            for (int k = 2; k < speakers; k++) o[k] += a * (s->level[k] += change[k]); /* 0 for a stereo sound */
        }
        memcpy(s->level, level, sizeof(float) * (size_t)speakers); done += n; idle = 0;
    }
}
int sdal_mix(short* out, int frames) {
    float mix[8 * 256]; int active = 0;
    while (frames > 0) {
        int n = frames < 256 ? frames : 256;
        memset(mix, 0, sizeof(float) * (size_t)(speakers * n));
        LOCK;
        if (has_context && !suspended) for (int i = 0; i < MAX_SOURCES; i++) if (sources[i].used && sources[i].state == AL_PLAYING) { active++; mix_source(&sources[i], mix, n); }
        UNLOCK;
        for (int i = 0; i < speakers * n; i++) { float v = mix[i]; out[i] = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : lrintf(v)); }
        out += speakers * n; frames -= n;
    }
    return active;
}

/* ---- sources ------------------------------------------------------------------- */
static void release_queue(struct source* s) {
    for (int i = 0; i < s->queued; i++) if (s->queue[i]) buffers[s->queue[i] - 1].users--;
    s->queued = s->current = 0; s->at = 0;
}
static void reset_source(struct source* s) {
    unsigned* q = s->queue; int room = s->room; memset(s, 0, sizeof(*s)); s->queue = q; s->room = room;
    s->used = 1; s->state = AL_INITIAL; s->type = AL_UNDETERMINED; s->model = AL_INVERSE_DISTANCE_CLAMPED; s->gain = s->max_gain = s->pitch = s->ref = s->rolloff = 1; s->max_dist = 3.4028235e38f; s->inner = s->outer = 360;
}
API void alGenSources(int n, unsigned* out) {
    LOCK; int free = 0; for (int i = 0; i < MAX_SOURCES; i++) free += !sources[i].used;
    if (n < 0) fail(AL_INVALID_VALUE); else if (n > free) fail(AL_OUT_OF_MEMORY);
    else for (int i = 0, k = 0; k < n; i++) if (!sources[i].used) { reset_source(&sources[i]); out[k++] = (unsigned)i + 1; }
    UNLOCK;
}
API void alDeleteSources(int n, const unsigned* in) {
    LOCK; int ok = n >= 0; if (!ok) fail(AL_INVALID_VALUE);
    for (int i = 0; i < n && ok; i++) ok = src(in[i]) != 0;
    for (int i = 0; i < n && ok; i++) { struct source* s = &sources[in[i] - 1]; if (s->used) { release_queue(s); s->used = 0; } }
    UNLOCK;
}
API char alIsSource(unsigned n) { LOCK; char r = n && n <= MAX_SOURCES && sources[n - 1].used; UNLOCK; return r; }

static int total_frames(const struct source* s, int upto) { int t = 0; for (int i = 0; i < upto; i++) if (s->queue[i]) t += buffers[s->queue[i] - 1].frames; return t; }
static const struct buffer* first_buffer(const struct source* s) { for (int i = 0; i < s->queued; i++) if (s->queue[i]) return &buffers[s->queue[i] - 1]; return 0; }
static void seek(struct source* s, int what, double v) {
    const struct buffer* b = first_buffer(s); double f = v;
    if (!b) return;
    if (what == AL_SEC_OFFSET) f = v * b->freq; else if (what == AL_BYTE_OFFSET) f = floor(v / (b->channels * b->bits / 8));
    if (f < 0 || f >= total_frames(s, s->queued)) { fail(AL_INVALID_VALUE); return; }
    int i = 0; while (f >= (s->queue[i] ? buffers[s->queue[i] - 1].frames : 0)) { if (s->queue[i]) f -= buffers[s->queue[i] - 1].frames; i++; }
    s->current = i; s->at = f; s->fresh = 1;
}
static void set_source(unsigned name, int what, const float* v, int n) {
    struct source* s = src(name); if (!s) return;
    if ((n == 3) != (what == AL_POSITION || what == AL_VELOCITY || what == AL_DIRECTION)) { fail(AL_INVALID_ENUM); return; }
    for (int i = 0; i < n; i++) if (!isfinite(v[i]) && what != AL_MAX_DISTANCE) { fail(AL_INVALID_VALUE); return; }
#define SET(field, good) do { if (good) s->field = *v; else fail(AL_INVALID_VALUE); } while (0)
    switch (what) {
    case AL_POSITION: memcpy(s->pos, v, 12); break;
    case AL_VELOCITY: memcpy(s->vel, v, 12); break;
    case AL_DIRECTION: memcpy(s->dir, v, 12); break;
    case AL_PITCH: SET(pitch, *v > 0); break;
    case AL_GAIN: SET(gain, *v >= 0); break;
    case AL_MIN_GAIN: SET(min_gain, *v >= 0 && *v <= 1); break;
    case AL_MAX_GAIN: SET(max_gain, *v >= 0 && *v <= 1); break;
    case AL_REFERENCE_DISTANCE: SET(ref, *v >= 0); break;
    case AL_ROLLOFF_FACTOR: SET(rolloff, *v >= 0); break;
    case AL_MAX_DISTANCE: SET(max_dist, *v >= 0); break;
    case AL_CONE_INNER_ANGLE: SET(inner, *v >= 0 && *v <= 360); break;
    case AL_CONE_OUTER_ANGLE: SET(outer, *v >= 0 && *v <= 360); break;
    case AL_CONE_OUTER_GAIN: SET(outer_gain, *v >= 0 && *v <= 1); break;
    case AL_SEC_OFFSET: case AL_SAMPLE_OFFSET: case AL_BYTE_OFFSET: seek(s, what, *v); break;
    default: fail(AL_INVALID_ENUM);
    }
#undef SET
}
static int grow_queue(struct source* s, int n) {
    if (n <= s->room) return 1;
    unsigned* q = realloc(s->queue, sizeof(*q) * (size_t)(n + QUEUE_STEP)); if (!q) { fail(AL_OUT_OF_MEMORY); return 0; }
    s->queue = q; s->room = n + QUEUE_STEP; return 1;
}
static void set_source_i(unsigned name, int what, int v) {
    struct source* s = src(name); if (!s) return;
    switch (what) {
    case AL_SOURCE_RELATIVE: case AL_LOOPING:
        if (v != 0 && v != 1) fail(AL_INVALID_VALUE); else if (what == AL_LOOPING) s->looping = v; else s->relative = v;
        break;
    case AL_DISTANCE_MODEL: if (is_model(v)) s->model = v; else fail(AL_INVALID_VALUE); break;
    case AL_BUFFER:
        if (s->state == AL_PLAYING || s->state == AL_PAUSED) { fail(AL_INVALID_OPERATION); break; }
        if (v && (v < 0 || v > buffer_room || !buffers[v - 1].used)) { fail(AL_INVALID_VALUE); break; }
        if (!grow_queue(s, 1)) break;
        release_queue(s); s->type = AL_UNDETERMINED;
        if (v) { s->queue[0] = (unsigned)v; s->queued = 1; buffers[v - 1].users++; s->type = AL_STATIC; }
        break;
    case AL_SAMPLE_OFFSET: case AL_BYTE_OFFSET: seek(s, what, v); break;
    default: { float f = (float)v; set_source(name, what, &f, 1); }
    }
}
static int three(int what) { return what == AL_POSITION || what == AL_VELOCITY || what == AL_DIRECTION ? 3 : 1; }
API void alSourcef(unsigned n, int what, float v) { LOCK; set_source(n, what, &v, 1); UNLOCK; }
API void alSource3f(unsigned n, int what, float a, float b, float c) { float v[3] = {a, b, c}; LOCK; set_source(n, what, v, 3); UNLOCK; }
API void alSourcefv(unsigned n, int what, const float* v) { LOCK; if (!v) fail(AL_INVALID_VALUE); else set_source(n, what, v, three(what)); UNLOCK; }
API void alSourcei(unsigned n, int what, int v) { LOCK; set_source_i(n, what, v); UNLOCK; }
API void alSource3i(unsigned n, int what, int a, int b, int c) { alSource3f(n, what, (float)a, (float)b, (float)c); }
API void alSourceiv(unsigned n, int what, const int* v) { if (three(what) == 3) alSource3i(n, what, v[0], v[1], v[2]); else alSourcei(n, what, *v); }

static int get_source(unsigned name, int what, double* v) { /* number of values, 0 = error */
    const struct source* s = src(name); if (!s) return 0;
    const float* f = 0; int processed = s->looping ? 0 : s->state == AL_INITIAL ? 0 : s->current;
    switch (what) {
    case AL_POSITION: f = s->pos; break; case AL_VELOCITY: f = s->vel; break; case AL_DIRECTION: f = s->dir; break;
    case AL_PITCH: *v = s->pitch; return 1; case AL_GAIN: *v = s->gain; return 1; case AL_MIN_GAIN: *v = s->min_gain; return 1; case AL_MAX_GAIN: *v = s->max_gain; return 1;
    case AL_REFERENCE_DISTANCE: *v = s->ref; return 1; case AL_ROLLOFF_FACTOR: *v = s->rolloff; return 1; case AL_MAX_DISTANCE: *v = s->max_dist; return 1;
    case AL_CONE_INNER_ANGLE: *v = s->inner; return 1; case AL_CONE_OUTER_ANGLE: *v = s->outer; return 1; case AL_CONE_OUTER_GAIN: *v = s->outer_gain; return 1;
    case AL_SOURCE_RELATIVE: *v = s->relative; return 1; case AL_LOOPING: *v = s->looping; return 1; case AL_SOURCE_STATE: *v = s->state; return 1; case AL_SOURCE_TYPE: *v = s->type; return 1; case AL_DISTANCE_MODEL: *v = s->model; return 1;
    case AL_BUFFERS_QUEUED: *v = s->queued; return 1; case AL_BUFFERS_PROCESSED: *v = s->type == AL_STATIC ? 0 : processed; return 1;
    case AL_BUFFER: *v = s->queued ? s->queue[s->current < s->queued ? s->current : s->queued - 1] : 0; return 1;
    case AL_SEC_OFFSET: case AL_SAMPLE_OFFSET: case AL_BYTE_OFFSET: {
        const struct buffer* b = first_buffer(s); double at = 0;
        if (b && (s->state == AL_PLAYING || s->state == AL_PAUSED)) at = total_frames(s, s->current) + s->at;
        *v = !b ? 0 : what == AL_SEC_OFFSET ? at / b->freq : what == AL_SAMPLE_OFFSET ? floor(at) : floor(at) * b->channels * b->bits / 8; return 1; }
    }
    if (!f) { fail(AL_INVALID_ENUM); return 0; }
    for (int i = 0; i < 3; i++) v[i] = f[i];
    return 3;
}
static int as_int(double v) { return v >= 2147483647.0 ? 2147483647 : v <= -2147483648.0 ? -2147483647 - 1 : (int)v; }
#define GETTER(name, type, conv, get) API void name(unsigned n, int what, type* out) { double v[6]; LOCK; int c = get(n, what, v); for (int i = 0; i < c; i++) out[i] = conv(v[i]); UNLOCK; }
GETTER(alGetSourcefv, float, (float), get_source)
GETTER(alGetSourceiv, int, as_int, get_source)
static void get_one(unsigned n, int what, int three_wanted, double* v, int* count) { *count = get_source(n, what, v); if (*count && (*count == 3) != three_wanted) { fail(AL_INVALID_ENUM); *count = 0; } }
API void alGetSourcef(unsigned n, int what, float* out) { double v[3]; int c; LOCK; get_one(n, what, 0, v, &c); if (c) *out = (float)v[0]; UNLOCK; }
API void alGetSourcei(unsigned n, int what, int* out) { double v[3]; int c; LOCK; get_one(n, what, 0, v, &c); if (c) *out = as_int(v[0]); UNLOCK; }
API void alGetSource3f(unsigned n, int what, float* a, float* b, float* d) { double v[3]; int c; LOCK; get_one(n, what, 1, v, &c); if (c) { *a = (float)v[0]; *b = (float)v[1]; *d = (float)v[2]; } UNLOCK; }
API void alGetSource3i(unsigned n, int what, int* a, int* b, int* d) { double v[3]; int c; LOCK; get_one(n, what, 1, v, &c); if (c) { *a = as_int(v[0]); *b = as_int(v[1]); *d = as_int(v[2]); } UNLOCK; }

enum { PLAY, PAUSE, STOP, REWIND };
static void control(struct source* s, int what) {
    switch (what) {
    case PLAY:
        if (s->state != AL_PAUSED) { if (s->state == AL_PLAYING || s->state == AL_STOPPED) { s->current = 0; s->at = 0; } s->fresh = 1; }
        s->state = AL_PLAYING; if (!first_buffer(s)) finish(s);
        break;
    case PAUSE: if (s->state == AL_PLAYING) s->state = AL_PAUSED; break;
    case STOP: if (s->state != AL_INITIAL) finish(s); break;
    case REWIND: s->state = AL_INITIAL; s->current = 0; s->at = 0; break;
    }
}
static void control_all(int n, const unsigned* in, int what) {
    LOCK; int ok = n >= 0; if (!ok) fail(AL_INVALID_VALUE);
    for (int i = 0; i < n && ok; i++) ok = src(in[i]) != 0;
    for (int i = 0; i < n && ok; i++) control(&sources[in[i] - 1], what);
    UNLOCK;
}
API void alSourcePlayv(int n, const unsigned* s) { control_all(n, s, PLAY); }
API void alSourcePausev(int n, const unsigned* s) { control_all(n, s, PAUSE); }
API void alSourceStopv(int n, const unsigned* s) { control_all(n, s, STOP); }
API void alSourceRewindv(int n, const unsigned* s) { control_all(n, s, REWIND); }
API void alSourcePlay(unsigned s) { control_all(1, &s, PLAY); }
API void alSourcePause(unsigned s) { control_all(1, &s, PAUSE); }
API void alSourceStop(unsigned s) { control_all(1, &s, STOP); }
API void alSourceRewind(unsigned s) { control_all(1, &s, REWIND); }

API void alSourceQueueBuffers(unsigned name, int n, const unsigned* in) {
    LOCK; struct source* s = src(name);
    if (s) {
        const struct buffer* have = first_buffer(s); int ok = 1;
        if (n < 0) { fail(AL_INVALID_VALUE); ok = 0; } else if (s->type == AL_STATIC) { fail(AL_INVALID_OPERATION); ok = 0; }
        for (int i = 0; i < n && ok; i++) if (in[i]) {
            const struct buffer* b = buf(in[i]); ok = b != 0;
            if (ok && have && (have->freq != b->freq || have->bits != b->bits || have->channels != b->channels)) { fail(AL_INVALID_OPERATION); ok = 0; }
            if (!have) have = b;
        }
        if (ok && n && grow_queue(s, s->queued + n)) {
            for (int i = 0; i < n; i++) { s->queue[s->queued++] = in[i]; if (in[i]) buffers[in[i] - 1].users++; }
            s->type = AL_STREAMING;
            if (s->state == AL_STOPPED) s->at = 0; /* played ones stay "processed"; Play starts from the front of the queue */
        }
    }
    UNLOCK;
}
API void alSourceUnqueueBuffers(unsigned name, int n, unsigned* out) {
    LOCK; struct source* s = src(name);
    if (s) {
        int ready = s->looping || s->type != AL_STREAMING || s->state == AL_INITIAL ? 0 : s->current;
        if (n < 0 || n > ready) fail(AL_INVALID_VALUE);
        else if (n) {
            for (int i = 0; i < n; i++) { out[i] = s->queue[i]; if (out[i]) buffers[out[i] - 1].users--; }
            memmove(s->queue, s->queue + n, sizeof(*s->queue) * (size_t)(s->queued - n)); s->queued -= n; s->current -= n;
            if (!s->queued) s->type = AL_UNDETERMINED;
        }
    }
    UNLOCK;
}

/* ---- buffers ------------------------------------------------------------------- */
API void alGenBuffers(int n, unsigned* out) {
    LOCK; int free = 0; for (int i = 0; i < buffer_room; i++) free += !buffers[i].used;
    if (n < 0) { fail(AL_INVALID_VALUE); n = 0; }
    if (n > free) {
        int room = buffer_room + n - free + 64; struct buffer* b = realloc(buffers, sizeof(*b) * (size_t)room);
        if (!b) { fail(AL_OUT_OF_MEMORY); n = 0; } else { memset(b + buffer_room, 0, sizeof(*b) * (size_t)(room - buffer_room)); buffers = b; buffer_room = room; }
    }
    for (int i = 0, k = 0; k < n; i++) if (!buffers[i].used) { buffers[i] = (struct buffer){.used = 1, .freq = SDAL_RATE, .bits = 16, .channels = 1}; out[k++] = (unsigned)i + 1; }
    UNLOCK;
}
API void alDeleteBuffers(int n, const unsigned* in) {
    LOCK; int ok = n >= 0; if (!ok) fail(AL_INVALID_VALUE);
    for (int i = 0; i < n && ok; i++) if (in[i]) { const struct buffer* b = buf(in[i]); ok = b != 0; if (b && b->users) { fail(AL_INVALID_OPERATION); ok = 0; } }
    for (int i = 0; i < n && ok; i++) if (in[i] && buffers[in[i] - 1].used) { free(buffers[in[i] - 1].pcm); memset(&buffers[in[i] - 1], 0, sizeof(struct buffer)); }
    UNLOCK;
}
API char alIsBuffer(unsigned n) { LOCK; char r = !n || (n <= (unsigned)buffer_room && buffers[n - 1].used); UNLOCK; return r; }
API void alBufferData(unsigned name, int format, const void* data, int bytes, int freq) {
    int channels = format == AL_FORMAT_STEREO8 || format == AL_FORMAT_STEREO16 ? 2 : 1, bits = format == AL_FORMAT_MONO16 || format == AL_FORMAT_STEREO16 ? 16 : 8, frame = channels * bits / 8;
    LOCK; struct buffer* b = buf(name);
    if (!b) { UNLOCK; return; }
    if (format < AL_FORMAT_MONO8 || format > AL_FORMAT_STEREO16) fail(AL_INVALID_ENUM);
    else if (bytes < 0 || bytes % frame || freq <= 0 || (bytes && !data)) fail(AL_INVALID_VALUE);
    else if (b->users) fail(AL_INVALID_OPERATION);
    else {
        int n = bytes / (bits / 8); short* pcm = n ? malloc(sizeof(short) * (size_t)n) : 0;
        if (n && !pcm) fail(AL_OUT_OF_MEMORY);
        else {
            if (bits == 16) { if (n) memcpy(pcm, data, (size_t)bytes); } else for (int i = 0; i < n; i++) pcm[i] = (short)((((const unsigned char*)data)[i] - 128) * 256);
            free(b->pcm); b->pcm = pcm; b->bytes = bytes; b->freq = freq; b->bits = bits; b->channels = channels; b->frames = n / channels;
        }
    }
    UNLOCK;
}
static int get_buffer(unsigned name, int what, double* v) {
    const struct buffer* b = buf(name); if (!b) return 0;
    switch (what) { case AL_FREQUENCY: *v = b->freq; return 1; case AL_BITS: *v = b->bits; return 1; case AL_CHANNELS: *v = b->channels; return 1; case AL_SIZE: *v = b->bytes; return 1; }
    fail(AL_INVALID_ENUM); return 0;
}
GETTER(alGetBufferfv, float, (float), get_buffer)
GETTER(alGetBufferiv, int, as_int, get_buffer)
GETTER(alGetBufferf, float, (float), get_buffer)
GETTER(alGetBufferi, int, as_int, get_buffer)
/* AL 1.1 defines no settable property of a buffer. */
static void no_property(unsigned n) { LOCK; if (buf(n)) fail(AL_INVALID_ENUM); UNLOCK; }
API void alBufferf(unsigned n, int w, float v) { (void)w; (void)v; no_property(n); }
API void alBuffer3f(unsigned n, int w, float a, float b, float c) { (void)w; (void)a; (void)b; (void)c; no_property(n); }
API void alBufferfv(unsigned n, int w, const float* v) { (void)w; (void)v; no_property(n); }
API void alBufferi(unsigned n, int w, int v) { (void)w; (void)v; no_property(n); }
API void alBuffer3i(unsigned n, int w, int a, int b, int c) { (void)w; (void)a; (void)b; (void)c; no_property(n); }
API void alBufferiv(unsigned n, int w, const int* v) { (void)w; (void)v; no_property(n); }
API void alGetBuffer3f(unsigned n, int w, float* a, float* b, float* c) { (void)w; (void)a; (void)b; (void)c; no_property(n); }
API void alGetBuffer3i(unsigned n, int w, int* a, int* b, int* c) { (void)w; (void)a; (void)b; (void)c; no_property(n); }

/* ---- listener ------------------------------------------------------------------ */
static void set_listener(int what, const float* v, int n) {
    int want = what == AL_GAIN ? 1 : what == AL_POSITION || what == AL_VELOCITY ? 3 : what == AL_ORIENTATION ? 6 : 0;
    if (!want || (n && n != want)) { fail(AL_INVALID_ENUM); return; }
    for (int i = 0; i < want; i++) if (!isfinite(v[i])) { fail(AL_INVALID_VALUE); return; }
    if (want == 1) { if (*v < 0) fail(AL_INVALID_VALUE); else listener.gain = *v; }
    else memcpy(what == AL_POSITION ? listener.pos : what == AL_VELOCITY ? listener.vel : listener.orient, v, sizeof(float) * (size_t)want);
}
API void alListenerf(int what, float v) { LOCK; set_listener(what, &v, 1); UNLOCK; }
API void alListener3f(int what, float a, float b, float c) { float v[3] = {a, b, c}; LOCK; set_listener(what, v, 3); UNLOCK; }
API void alListenerfv(int what, const float* v) { LOCK; if (!v) fail(AL_INVALID_VALUE); else set_listener(what, v, 0); UNLOCK; }
API void alListeneri(int what, int v) { alListenerf(what, (float)v); }
API void alListener3i(int what, int a, int b, int c) { alListener3f(what, (float)a, (float)b, (float)c); }
API void alListeneriv(int what, const int* in) { float v[6]; int n = what == AL_ORIENTATION ? 6 : what == AL_GAIN ? 1 : 3; for (int i = 0; i < n; i++) v[i] = (float)in[i]; alListenerfv(what, v); }
static int get_listener(int what, double* v) {
    const float* f; int n;
    switch (what) { case AL_GAIN: f = &listener.gain; n = 1; break; case AL_POSITION: f = listener.pos; n = 3; break; case AL_VELOCITY: f = listener.vel; n = 3; break; case AL_ORIENTATION: f = listener.orient; n = 6; break;
    default: fail(AL_INVALID_ENUM); return 0; }
    for (int i = 0; i < n; i++) v[i] = f[i];
    return n;
}
#define LGETTER(name, type, conv) API void name(int what, type* out) { double v[6]; LOCK; int c = get_listener(what, v); for (int i = 0; i < c; i++) out[i] = conv(v[i]); UNLOCK; }
LGETTER(alGetListenerfv, float, (float))
LGETTER(alGetListeneriv, int, as_int)
API void alGetListenerf(int what, float* out) { if (what == AL_GAIN) alGetListenerfv(what, out); else { LOCK; fail(AL_INVALID_ENUM); UNLOCK; } }
API void alGetListeneri(int what, int* out) { if (what == AL_GAIN) alGetListeneriv(what, out); else { LOCK; fail(AL_INVALID_ENUM); UNLOCK; } }
API void alGetListener3f(int what, float* a, float* b, float* c) { double v[6]; LOCK; if (get_listener(what, v) == 3) { *a = (float)v[0]; *b = (float)v[1]; *c = (float)v[2]; } else fail(AL_INVALID_ENUM); UNLOCK; }
API void alGetListener3i(int what, int* a, int* b, int* c) { double v[6]; LOCK; if (get_listener(what, v) == 3) { *a = as_int(v[0]); *b = as_int(v[1]); *c = as_int(v[2]); } else fail(AL_INVALID_ENUM); UNLOCK; }

/* ---- state --------------------------------------------------------------------- */
API void alDistanceModel(int m) { LOCK; if (!is_model(m)) fail(AL_INVALID_VALUE); else common_model = m; UNLOCK; }
#define STATE(name, var, good) API void name(float v) { LOCK; if (!(good) || !isfinite(v)) fail(AL_INVALID_VALUE); else var = v; UNLOCK; }
STATE(alDopplerFactor, doppler_factor, v >= 0)
STATE(alDopplerVelocity, doppler_velocity, v > 0)
STATE(alSpeedOfSound, speed, v > 0)
static void enable(int w, int on) { LOCK; if (w == AL_SOURCE_DISTANCE_MODEL) own_models = on; else fail(AL_INVALID_ENUM); UNLOCK; }
API void alEnable(int w) { enable(w, 1); }
API void alDisable(int w) { enable(w, 0); }
API char alIsEnabled(int w) { LOCK; int r = 0; if (w == AL_SOURCE_DISTANCE_MODEL) r = own_models; else fail(AL_INVALID_ENUM); UNLOCK; return (char)r; }
API double alGetDouble(int what) {
    double r = 0; LOCK;
    switch (what) { case AL_DOPPLER_FACTOR: r = doppler_factor; break; case AL_DOPPLER_VELOCITY: r = doppler_velocity; break; case AL_SPEED_OF_SOUND: r = speed; break; case AL_DISTANCE_MODEL: r = common_model; break; default: fail(AL_INVALID_ENUM); }
    UNLOCK; return r;
}
API float alGetFloat(int w) { return (float)alGetDouble(w); }
API int alGetInteger(int w) { return as_int(alGetDouble(w)); }
API char alGetBoolean(int w) { return alGetDouble(w) != 0; }
API void alGetDoublev(int w, double* out) { *out = alGetDouble(w); }
API void alGetFloatv(int w, float* out) { *out = alGetFloat(w); }
API void alGetIntegerv(int w, int* out) { *out = alGetInteger(w); }
API void alGetBooleanv(int w, char* out) { *out = alGetBoolean(w); }
API int alGetError(void) { LOCK; int e = al_error; al_error = 0; UNLOCK; return e; }
#define EXTENSIONS "AL_EXT_EXPONENT_DISTANCE AL_EXT_LINEAR_DISTANCE AL_EXT_source_distance_model"
API const char* alGetString(int what) {
    switch (what) {
    case 0: return "No Error"; case AL_INVALID_NAME: return "Invalid Name"; case AL_INVALID_ENUM: return "Invalid Enum"; case AL_INVALID_VALUE: return "Invalid Value";
    case AL_INVALID_OPERATION: return "Invalid Operation"; case AL_OUT_OF_MEMORY: return "Out of Memory";
    case AL_VENDOR: return "SDOS"; case AL_VERSION: return "1.1 SDOS software mixer"; case AL_RENDERER: return "SDOS software mixer"; case AL_EXTENSIONS: return EXTENSIONS;
    }
    LOCK; fail(AL_INVALID_ENUM); UNLOCK; return 0;
}

static int in_list(const char* list, const char* name) {
    size_t n = strlen(name); if (!n) return 0;
    for (const char* p = list; (p = strstr(p, name)); p += n) if ((p == list || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return 1;
    return 0;
}
API char alIsExtensionPresent(const char* n) { return n && in_list(EXTENSIONS, n); }

/* ---- device and context -------------------------------------------------------- */
#define DEVICE_NAME "SDOS audio"
API void* alcOpenDevice(const char* name) {
    LOCK; void* r = 0;
    if (!is_open && (!name || !*name || !strcmp(name, DEVICE_NAME))) { is_open = 1; r = &device_object; } else alc_error = ALC_INVALID_VALUE;
    UNLOCK;
    if (r && !sdal_start()) { LOCK; is_open = 0; r = 0; alc_error = ALC_INVALID_DEVICE; UNLOCK; }
    return r;
}
static void clear_context(void) {
    for (int i = 0; i < MAX_SOURCES; i++) { release_queue(&sources[i]); free(sources[i].queue); }
    memset(sources, 0, sizeof(sources)); has_context = current = 0;
}
API char alcCloseDevice(void* d) {
    LOCK; int ok = d == &device_object && is_open; if (!ok) alc_error = ALC_INVALID_DEVICE; UNLOCK;
    if (!ok) return 0;
    sdal_stop(); /* ends the thread, which takes the lock */
    LOCK; clear_context(); for (int i = 0; i < buffer_room; i++) free(buffers[i].pcm);
    free(buffers); buffers = 0; buffer_room = 0; is_open = 0; UNLOCK; return 1;
}
API void* alcCreateContext(void* d, const int* attributes) {
    (void)attributes; void* r = 0; LOCK;
    if (d != &device_object || !is_open) alc_error = ALC_INVALID_DEVICE; else if (has_context) alc_error = ALC_INVALID_VALUE;
    else {
        memset(&listener, 0, sizeof(listener)); listener.gain = 1; listener.orient[2] = -1; listener.orient[4] = 1;
        doppler_factor = doppler_velocity = 1; speed = 343.3f; common_model = AL_INVERSE_DISTANCE_CLAMPED; al_error = suspended = own_models = 0; has_context = 1; r = &context_object;
    }
    UNLOCK; return r;
}
API char alcMakeContextCurrent(void* c) { LOCK; int ok = !c || (c == &context_object && has_context); if (ok) current = c != 0; else alc_error = ALC_INVALID_CONTEXT; UNLOCK; return (char)ok; }
API void alcProcessContext(void* c) { LOCK; if (c == &context_object) suspended = 0; UNLOCK; }
API void alcSuspendContext(void* c) { (void)c; /* only a hint, as in other implementations */ }
API void alcDestroyContext(void* c) { LOCK; if (c == &context_object && has_context) clear_context(); else alc_error = ALC_INVALID_CONTEXT; UNLOCK; }
API void* alcGetCurrentContext(void) { return current ? &context_object : 0; }
API void* alcGetContextsDevice(void* c) { return c == &context_object && has_context ? &device_object : 0; }
API int alcGetError(void* d) { (void)d; LOCK; int e = alc_error; alc_error = 0; UNLOCK; return e; }
API const char* alcGetString(void* d, int what) {
    (void)d;
    switch (what) {
    case 0: return "No Error"; case ALC_INVALID_DEVICE: return "Invalid Device"; case ALC_INVALID_CONTEXT: return "Invalid Context"; case ALC_INVALID_ENUM: return "Invalid Enum"; case ALC_INVALID_VALUE: return "Invalid Value";
    case ALC_DEFAULT_DEVICE_SPECIFIER: case ALC_DEFAULT_ALL_DEVICES_SPECIFIER: return DEVICE_NAME;
    case ALC_DEVICE_SPECIFIER: case ALC_ALL_DEVICES_SPECIFIER: return DEVICE_NAME "\0"; /* a list: two zeros end it */
    case ALC_EXTENSIONS: return "ALC_ENUMERATE_ALL_EXT ALC_ENUMERATION_EXT";
    }
    LOCK; alc_error = ALC_INVALID_ENUM; UNLOCK; return 0;
}
API void alcGetIntegerv(void* d, int what, int size, int* out) {
    static const int all[] = {ALC_FREQUENCY, SDAL_RATE, ALC_REFRESH, 50, ALC_SYNC, 0, ALC_MONO_SOURCES, MAX_SOURCES - 1, ALC_STEREO_SOURCES, 1, 0};
    enum { ALL = sizeof(all) / sizeof(*all) }; (void)d;
    if (size < 1 || !out) { LOCK; alc_error = ALC_INVALID_VALUE; UNLOCK; return; }
    if (what == ALC_MAJOR_VERSION || what == ALC_MINOR_VERSION) { *out = 1; return; }
    if (what == 0x313) { *out = is_open; return; }                    /* ALC_CONNECTED: newer games open the device again without it */
    if (what >= 0x1992 && what <= 0x1994) { *out = 0; return; }       /* ALC_HRTF_SOFT, its status, how many: asked without looking for the extension */
    if (what == ALC_ATTRIBUTES_SIZE) { *out = ALL; return; }
    if (what == ALC_ALL_ATTRIBUTES && size >= ALL) { memcpy(out, all, sizeof(all)); return; }
    for (int i = 0; i + 1 < ALL; i += 2) if (all[i] == what) { *out = all[i + 1]; return; }
    LOCK; alc_error = what == ALC_ALL_ATTRIBUTES ? ALC_INVALID_VALUE : ALC_INVALID_ENUM; UNLOCK;
}
API char alcIsExtensionPresent(void* d, const char* n) { (void)d; return n && in_list("ALC_ENUMERATE_ALL_EXT ALC_ENUMERATION_EXT", n); }
/* No recording. */
API void* alcCaptureOpenDevice(const char* n, unsigned f, int format, int size) { (void)n; (void)f; (void)format; (void)size; LOCK; alc_error = ALC_INVALID_VALUE; UNLOCK; return 0; }
API char alcCaptureCloseDevice(void* d) { (void)d; LOCK; alc_error = ALC_INVALID_DEVICE; UNLOCK; return 0; }
API void alcCaptureStart(void* d) { alcCaptureCloseDevice(d); }
API void alcCaptureStop(void* d) { alcCaptureCloseDevice(d); }
API void alcCaptureSamples(void* d, void* b, int n) { (void)b; (void)n; alcCaptureCloseDevice(d); }

static const struct { const char* name; int value; } enums[] = {
#define E(x) {#x, x}
    E(AL_SOURCE_DISTANCE_MODEL), E(AL_SOURCE_RELATIVE), E(AL_CONE_INNER_ANGLE), E(AL_CONE_OUTER_ANGLE), E(AL_PITCH), E(AL_POSITION), E(AL_DIRECTION), E(AL_VELOCITY), E(AL_LOOPING), E(AL_BUFFER), E(AL_GAIN), E(AL_MIN_GAIN), E(AL_MAX_GAIN),
    E(AL_ORIENTATION), E(AL_SOURCE_STATE), E(AL_INITIAL), E(AL_PLAYING), E(AL_PAUSED), E(AL_STOPPED), E(AL_BUFFERS_QUEUED), E(AL_BUFFERS_PROCESSED), E(AL_REFERENCE_DISTANCE), E(AL_ROLLOFF_FACTOR),
    E(AL_CONE_OUTER_GAIN), E(AL_MAX_DISTANCE), E(AL_SEC_OFFSET), E(AL_SAMPLE_OFFSET), E(AL_BYTE_OFFSET), E(AL_SOURCE_TYPE), E(AL_STATIC), E(AL_STREAMING), E(AL_UNDETERMINED), E(AL_FORMAT_MONO8),
    E(AL_FORMAT_MONO16), E(AL_FORMAT_STEREO8), E(AL_FORMAT_STEREO16), E(AL_FREQUENCY), E(AL_BITS), E(AL_CHANNELS), E(AL_SIZE), E(AL_INVALID_NAME), E(AL_INVALID_ENUM), E(AL_INVALID_VALUE), E(AL_INVALID_OPERATION),
    E(AL_OUT_OF_MEMORY), E(AL_VENDOR), E(AL_VERSION), E(AL_RENDERER), E(AL_EXTENSIONS), E(AL_DOPPLER_FACTOR), E(AL_DOPPLER_VELOCITY), E(AL_SPEED_OF_SOUND), E(AL_DISTANCE_MODEL), E(AL_INVERSE_DISTANCE),
    E(AL_INVERSE_DISTANCE_CLAMPED), E(AL_LINEAR_DISTANCE), E(AL_LINEAR_DISTANCE_CLAMPED), E(AL_EXPONENT_DISTANCE), E(AL_EXPONENT_DISTANCE_CLAMPED), E(ALC_MAJOR_VERSION), E(ALC_MINOR_VERSION),
    E(ALC_ATTRIBUTES_SIZE), E(ALC_ALL_ATTRIBUTES), E(ALC_DEFAULT_DEVICE_SPECIFIER), E(ALC_DEVICE_SPECIFIER), E(ALC_EXTENSIONS), E(ALC_FREQUENCY), E(ALC_REFRESH), E(ALC_SYNC), E(ALC_MONO_SOURCES),
    E(ALC_STEREO_SOURCES), E(ALC_DEFAULT_ALL_DEVICES_SPECIFIER), E(ALC_ALL_DEVICES_SPECIFIER), E(ALC_INVALID_DEVICE), E(ALC_INVALID_CONTEXT), E(ALC_INVALID_ENUM), E(ALC_INVALID_VALUE)
#undef E
};
static int enum_value(const char* n) { for (size_t i = 0; n && i < sizeof(enums) / sizeof(*enums); i++) if (!strcmp(n, enums[i].name)) return enums[i].value; return 0; }
API int alGetEnumValue(const char* n) { return enum_value(n); }
API int alcGetEnumValue(void* d, const char* n) { (void)d; return enum_value(n); }
