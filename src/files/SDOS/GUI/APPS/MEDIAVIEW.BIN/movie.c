#include "viewer.h"

static u32 be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}
static int tag(const u8* p, const char* s) {
    return p[0] == s[0] && p[1] == s[1] && p[2] == s[2] && p[3] == s[3];
}

static int metadata(const u8* data, usize size, unsigned depth, unsigned* budget) {
    if (depth > 12U) return 0;
    for (usize at = 0; at < size;) {
        if (size - at < 8U || !*budget) return 0;
        --*budget;
        u32 n = be32(data + at), header = 8U;
        const u8* t = data + at + 4U;
        if (n == 1U) {
            if (size - at < 16U || be32(data + at + 8U)) return 0;
            n = be32(data + at + 12U); header = 16U;
        } else if (!n) n = (u32)(size - at);
        if (n < header || n > size - at) return 0;
        const u8* p = data + at + header;
        usize len = n - header;
        if (tag(t, "cmov")) return -5;
        if (tag(t, "stz2")) return -6;
        u32 stride = 0;
        if (tag(t, "stts") || tag(t, "ctts") || tag(t, "co64")) stride = 8U;
        if (tag(t, "stsc")) stride = 12U;
        if (tag(t, "stco") || tag(t, "stss")) stride = 4U;
        if (stride) {
            if (len < 8U) return 0;
            u32 count = be32(p + 4U);
            if (count > MV_SAMPLE_LIMIT || count > (len - 8U) / stride) return 0;
            if (tag(t, "stts") || tag(t, "ctts")) {
                u32 samples = 0;
                for (u32 i = 0; i < count; i++) {
                    u32 run = be32(p + 8U + i * stride);
                    if (!run || run > MV_SAMPLE_LIMIT - samples) return 0;
                    samples += run;
                }
            }
        }
        if (tag(t, "stsz")) {
            if (len < 12U || be32(p + 8U) > MV_SAMPLE_LIMIT) return 0;
            if (!be32(p + 4U) && be32(p + 8U) > (len - 12U) / 4U) return 0;
        }
        if (tag(t, "stsd")) {
            if (len < 8U || be32(p + 4U) > 1024U) return 0;
            usize entry = 8U;
            for (u32 i = 0; i < be32(p + 4U); i++) {
                if (len - entry < 8U) return 0;
                u32 bytes = be32(p + entry), h = 8U;
                if (bytes == 1U) {
                    if (len - entry < 16U || be32(p + entry + 8U)) return 0;
                    bytes = be32(p + entry + 12U); h = 16U;
                }
                if (bytes < h || bytes > len - entry) return 0;
                entry += bytes;
            }
        }
        if (tag(t, "moov") || tag(t, "trak") || tag(t, "mdia") ||
            tag(t, "minf") || tag(t, "stbl") || tag(t, "edts") || tag(t, "dinf")) {
            int rc = metadata(p, len, depth + 1U, budget);
            if (rc <= 0) return rc;
        }
        at += n;
    }
    return 1;
}

int mv_metadata_valid(const u8* data, usize size, unsigned depth) {
    unsigned budget = 16384U;
    return size && size <= MV_METADATA_LIMIT && metadata(data, size, depth, &budget) > 0;
}

int mv_movie_open(struct MediaViewer* m) {
    const struct KernelApi* a = m->api;
    if (m->file_size > 0xfffffffeU)
        return mv_fail(m, "Unsupported MOV/MP4: files must be smaller than 4 GiB.");
    if (!a->uptime_ms) return mv_fail(m, "Playback clock API is unavailable.");
    if (mv_library(m, "/SDOS/LIBS/MEDIA/VIDEO/MP4.LIB", "media_api", SDOS_MP4_LIB_API, &m->mp4_lib) ||
        mv_library(m, "/SDOS/LIBS/MEDIA/VIDEO/CODEC/H264.LIB", "media_api", SDOS_H264_LIB_API, &m->h264_lib))
        return mv_fail(m, "Decoder unavailable: MP4/H264 library missing or incompatible.");
    const struct Mp4StreamApi* (*stream_api)(void) =
        (const struct Mp4StreamApi* (*)(void))a->lib_get_export(m->mp4_lib, "mp4_stream_api");
    m->annexb = (int (*)(const u8*, usize, u8, u8*, usize, usize*))a->lib_get_export(m->mp4_lib, "mp4_sample_to_annexb");
    m->decoder_create = (void* (*)(const struct KernelApi*))a->lib_get_export(m->h264_lib, "h264_decoder_create");
    m->decode = (int (*)(void*, const u8*, usize, struct H264DecodedFrame*))a->lib_get_export(m->h264_lib, "h264_decoder_decode");
    m->decoder_destroy = (void (*)(void*))a->lib_get_export(m->h264_lib, "h264_decoder_destroy");
    m->mp4 = stream_api ? stream_api() : 0;
    if (!m->mp4 || m->mp4->version != 1U || !m->mp4->create || !m->mp4->destroy ||
        !m->mp4->box || !m->mp4->video_info || !m->mp4->video_sample || !m->mp4->config ||
        !m->annexb || !m->decoder_create || !m->decode || !m->decoder_destroy)
        return mv_fail(m, "Decoder unavailable: MP4/H264 exports are incomplete.");
    m->index = m->mp4->create(a);
    if (!m->index) return mv_fail(m, "Out of memory creating movie index.");
    m->state = MV_SCANNING;
    m->message = "Reading local MOV/MP4 metadata...";
    return 0;
}

static int scan_box(struct MediaViewer* m, u32 now) {
    if (m->scan == m->file_size) {
        if (!m->have_moov) return mv_fail(m, "Invalid MOV/MP4: moov metadata is missing (incomplete recording or file).");
        if (m->mp4->video_info(m->index, &m->video))
            return mv_fail(m, "Unsupported MOV/MP4: no supported H.264 video track.");
        if (m->video.fragmented || !m->video.sample_count || m->video.sample_count > MV_SAMPLE_LIMIT)
            return mv_fail(m, "Unsupported MOV/MP4: fragmented or excessive sample table.");
        if (!m->video.timescale || !m->video.duration ||
            mv_milliseconds(m->video.duration, m->video.timescale) == 0x7fffffffU ||
            !m->video.width || !m->video.height || m->video.width > 1920U || m->video.height > 1088U ||
            !m->video.nal_length_size || m->video.nal_length_size > 4U)
            return mv_fail(m, "Unsupported MOV/MP4: invalid timing or dimensions above 1920x1088.");
        mv_movie_restart(m, now);
        return 1;
    }
    if (++m->boxes > MV_SAMPLE_LIMIT || m->file_size - m->scan < 8U)
        return mv_fail(m, "Invalid MOV/MP4: too many or truncated container boxes.");
    u8 header[16];
    if (mv_read(m, m->scan, header, 8U)) return -1;
    u32 n = be32(header), header_size = 8U;
    if (n == 1U) {
        if (m->file_size - m->scan < 16U || mv_read(m, m->scan + 8U, header + 8U, 8U))
            return mv_fail(m, m->state == MV_ERROR ? m->message : "Invalid MOV/MP4 extended box.");
        if (be32(header + 8U)) return mv_fail(m, "Unsupported MOV/MP4: 64-bit box exceeds file limit.");
        n = be32(header + 12U); header_size = 16U;
    }
    if (!n) n = (u32)(m->file_size - m->scan);
    if (n < header_size || n > m->file_size - m->scan)
        return mv_fail(m, "Invalid MOV/MP4: box extends beyond the file.");
    if (tag(header + 4U, "moof"))
        return mv_fail(m, "Unsupported MOV/MP4: fragmented playback is not supported by this viewer.");
    if (tag(header + 4U, "moov")) {
        if (m->have_moov) return mv_fail(m, "Invalid MOV/MP4: duplicate moov metadata.");
        if (n > MV_METADATA_LIMIT)
            return mv_fail(m, "MOV/MP4 metadata exceeds the 32 MiB safety limit.");
        u8* box = m->api->mem_alloc(n);
        if (!box) return mv_fail(m, "Out of memory reading movie metadata.");
        int rc = mv_read(m, m->scan, box, n);
        if (!rc) {
            unsigned budget = 16384U;
            int valid = metadata(box, n, 0, &budget);
            if (valid <= 0) rc = mv_fail(m, valid == -5 ?
                "Unsupported QuickTime: compressed cmov metadata. Remux to an ordinary MOV/MP4." : valid == -6 ?
                "Unsupported MOV/MP4: compact stz2 sample-size tables." :
                "Invalid MOV/MP4 metadata: truncated atom or malformed sample table.");
        }
        if (!rc) {
            int parsed = m->mp4->box(m->index, m->scan, box, n);
            if (parsed) rc = mv_fail(m, parsed == -2 ? "Out of memory indexing MOV/MP4 metadata." :
                "Unsupported video codec: requires avc1/avc3 H.264, not HEVC, ProRes, or Motion JPEG.");
        }
        m->api->mem_free(box);
        if (rc) return -1;
        m->have_moov = 1;
    }
    m->scan += n;
    return 0;
}

static u8 channel(int value) { return value < 0 ? 0 : value > 255 ? 255 : (u8)value; }
static int picture(struct MediaViewer* m, const struct H264DecodedFrame* f) {
    if (!f->data || !f->width || !f->height || f->width > 1920U || f->height > 1088U ||
        (f->width & 1U) || (f->height & 1U))
        return mv_fail(m, "Unsupported H.264 output: requires even-sized 8-bit YUV420.");
    usize pixels = (usize)f->width * f->height;
    if (m->bitmap.width != f->width || m->bitmap.height != f->height) {
        u8* p = m->api->mem_alloc(pixels);
        if (!p) return mv_fail(m, "Out of memory for decoded video frame.");
        if (m->bitmap.pixels) m->api->mem_free(m->bitmap.pixels);
        m->bitmap.pixels = p; m->bitmap.width = f->width; m->bitmap.height = f->height;
    }
    int scale = f->full_range ? 256 : 298;
    int rc = f->color_matrix ? (f->full_range ? 403 : 459) : (f->full_range ? 359 : 409);
    int gc1 = f->color_matrix ? (f->full_range ? 48 : 55) : (f->full_range ? 88 : 100);
    int gc2 = f->color_matrix ? (f->full_range ? 120 : 136) : (f->full_range ? 183 : 208);
    int bc = f->color_matrix ? (f->full_range ? 475 : 541) : (f->full_range ? 454 : 516);
    for (u32 y = 0; y < f->height; y++) {
        for (u32 x = 0; x < f->width; x++) {
            usize at = (usize)y * f->width + x;
            usize uv = (usize)(y / 2U) * (f->width / 2U) + x / 2U;
            int luma = f->data[at] - (f->full_range ? 0 : 16);
            int cb = f->data[pixels + uv] - 128, cr = f->data[pixels + pixels / 4U + uv] - 128;
            if (luma < 0) luma = 0;
            u32 r = channel((scale * luma + rc * cr + 128) >> 8);
            u32 g = channel((scale * luma - gc1 * cb - gc2 * cr + 128) >> 8);
            u32 b = channel((scale * luma + bc * cb + 128) >> 8);
            m->bitmap.pixels[at] = media_palette(r, g, b);
        }
        if (!(y % 32U) && m->api->yield) m->api->yield();
    }
    return 0;
}

static int decode_sample(struct MediaViewer* m, struct H264DecodedFrame* frame) {
    struct Mp4VideoSample s;
    if (m->mp4->video_sample(m->index, m->input_frame, &s))
        return mv_fail(m, "Invalid MOV/MP4: sample table lookup failed.");
    if (!s.size || s.size > MV_PACKET_LIMIT || s.offset > m->file_size || s.size > m->file_size - s.offset)
        return mv_fail(m, "Invalid/unsupported MOV/MP4: sample outside file or over 4 MiB.");
    if (!s.duration || (m->frame_ticks && m->frame_ticks != s.duration))
        return mv_fail(m, "Unsupported MOV/MP4: this basic viewer requires constant frame timing.");
    m->frame_ticks = s.duration;
    usize config_size = 0, packet_size = 0;
    if (!m->input_frame && (m->mp4->config(m->index, 0, 0, 0, &config_size) || !config_size || config_size > 65536U))
        return mv_fail(m, "Unsupported H.264: missing or invalid AVC configuration.");
    u8* sample = m->api->mem_alloc(s.size);
    if (!sample) return mv_fail(m, "Out of memory reading video sample.");
    int result = -1;
    if (mv_read(m, s.offset, sample, s.size)) goto done;
    if (m->annexb(sample, s.size, m->video.nal_length_size, 0, 0, &packet_size) ||
        !packet_size || packet_size > MV_PACKET_LIMIT - config_size) {
        mv_fail(m, "Invalid/unsupported H.264 packet or packet exceeds 4 MiB."); goto done;
    }
    u8* packet = m->api->mem_alloc(config_size + packet_size);
    if (!packet) { mv_fail(m, "Out of memory converting H.264 packet."); goto done; }
    usize written = 0;
    if ((config_size && (m->mp4->config(m->index, 0, packet, config_size, &written) || written != config_size)) ||
        m->annexb(sample, s.size, m->video.nal_length_size, packet + config_size, packet_size, &written) ||
        written != packet_size) mv_fail(m, "Invalid AVC configuration or sample.");
    else {
        result = m->decode(m->decoder, packet, packet_size + config_size, frame);
        m->input_frame++;
    }
    m->api->mem_free(packet);
done:
    m->api->mem_free(sample);
    return result;
}

int mv_movie_step(struct MediaViewer* m, u32 now) {
    if (m->state == MV_SCANNING) {
        int rc = 0;      /* a long recording has a box for every second of it */
        for (int i = 0; i < 32 && !rc && m->state == MV_SCANNING; i++) rc = scan_box(m, now);
        return rc;
    }
    if (m->state != MV_PLAYING) return 0;
    if (m->output_frame) {
        if (m->frame_ticks > 0xffffffffU / m->output_frame)
            return mv_fail(m, "Unsupported MOV/MP4: playback timestamp overflow.");
        u32 due = mv_milliseconds(m->frame_ticks * m->output_frame, m->video.timescale);
        if ((u32)(now - m->start_ms) < due) return 0;
    }
    struct H264DecodedFrame f;
    mv_zero(&f, sizeof(f));
    int rc;
    if (m->input_frame < m->video.sample_count) rc = decode_sample(m, &f);
    else {
        if (++m->drain_count > 32U)
            return mv_fail(m, "H.264 decoder exceeded bounded end-of-stream drain.");
        rc = m->decode(m->decoder, 0, 0, &f);
        if (rc == 1) {
            if (m->output_frame != m->video.sample_count)
                return mv_fail(m, "H.264 decode incomplete: not all video frames were produced.");
            m->state = MV_ENDED; m->message = "Ended - R to replay (video only, no audio).";
            return 1;
        }
    }
    if (rc < 0) {
        if (m->state != MV_ERROR) mv_fail(m, rc == -5 ? "Out of memory in H.264 decoder." :
            "H.264 decode failed: corrupt or unsupported stream (8-bit YUV420 required).");
        return -1;
    }
    if (!rc) {
        if (m->output_frame >= m->video.sample_count)
            return mv_fail(m, "Invalid H.264 stream: too many output frames.");
        if (picture(m, &f)) return -1;
        if (!m->output_frame) m->start_ms = now;
        m->output_frame++;
        return 1;
    }
    return 0;
}

void mv_movie_restart(struct MediaViewer* m, u32 now) {
    if (!m->index || !m->have_moov || m->state == MV_ERROR) return;
    if (m->decoder) m->decoder_destroy(m->decoder);
    m->decoder = m->decoder_create(m->api);
    if (!m->decoder) { mv_fail(m, "Could not allocate/create H.264 decoder."); return; }
    m->input_frame = m->output_frame = m->drain_count = m->frame_ticks = 0;
    m->start_ms = now;
    m->state = MV_PLAYING;
    m->message = "Playing - Space pauses; R replays. Video only, no audio.";
}

void mv_movie_toggle(struct MediaViewer* m, u32 now) {
    if (m->state == MV_PLAYING) {
        m->paused_ms = now; m->state = MV_PAUSED;
        m->message = "Paused - Space resumes; R replays. Video only, no audio.";
    } else if (m->state == MV_PAUSED) {
        m->start_ms += now - m->paused_ms; m->state = MV_PLAYING;
        m->message = "Playing - Space pauses; R replays. Video only, no audio.";
    } else if (m->state == MV_ENDED) mv_movie_restart(m, now);
}
