#include "video_lib.h"

#define MP4_MAX_DEPTH 12U

int mp4_probe_impl(const u8* data, usize size);

struct Mp4Track {
    struct Mp4VideoInfo info;
    struct Mp4AudioInfo audio_info;
    int is_video;
    int is_audio;
    int has_codec;
    const u8* avcc;
    usize avcc_size;
    const u8* audio_config;
    usize audio_config_size;
    const u8* stsz;
    usize stsz_size;
    const u8* stco;
    usize stco_size;
    const u8* co64;
    usize co64_size;
    const u8* stsc;
    usize stsc_size;
    const u8* stts;
    usize stts_size;
    const u8* stss;
    usize stss_size;
};

struct Mp4FragmentDefaults {
    u32 duration;
    u32 size;
    u32 flags;
};

struct Mp4FragmentContext {
    u32 track_id;
    u32 base_offset;
    u32 decode_time;
    u32 default_duration;
    u32 default_size;
    u32 default_flags;
};

struct Mp4FragmentSample {
    u32 offset;
    u32 size;
    u32 duration;
    u32 decode_time;
    u32 flags;
};

static u16 read_be16(const u8* p) {
    return (u16)(((u16)p[0] << 8) | p[1]);
}

static u32 read_be32(const u8* p) {
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
           ((u32)p[2] << 8) | p[3];
}

/* QuickTime permits extended-size atoms at any nesting level, not only
 * around mdat. Public sample offsets remain 32-bit in this ABI. */
static int atom(const u8* data, usize available, u32* size, usize* header) {
    if (available < 8U) return 0;
    *size = read_be32(data); *header = 8U;
    if (*size == 1U) {
        if (available < 16U || read_be32(data + 8U)) return 0;
        *size = read_be32(data + 12U); *header = 16U;
    } else if (!*size) {
        if (available > 0xffffffffU) return 0;
        *size = (u32)available;
    }
    return *size >= *header && *size <= available;
}

/* A table of count entries behind its head. The product can be too large for 32 bits. */
static int table_fits(usize size, usize head, u32 count, u32 entry) {
    return size >= head && count <= (size - head) / entry;
}

static void memory_zero(void* data, usize size) {
    u8* p = (u8*)data;
    usize i;
    for (i = 0U; i < size; i++) p[i] = 0U;
}

static int type_is(const u8* p, const char* type) {
    return p[0] == (u8)type[0] && p[1] == (u8)type[1] &&
           p[2] == (u8)type[2] && p[3] == (u8)type[3];
}

static int container_type(const u8* type) {
    return type_is(type, "moov") || type_is(type, "mdia") ||
           type_is(type, "minf") || type_is(type, "stbl") ||
           type_is(type, "dinf") || type_is(type, "edts") ||
           type_is(type, "udta") || type_is(type, "meta") ||
           type_is(type, "ilst");
}

static void copy_codec(char out[8], const u8* type) {
    out[0] = (char)type[0];
    out[1] = (char)type[1];
    out[2] = (char)type[2];
    out[3] = (char)type[3];
    out[4] = 0;
}

static void parse_avcc(const u8* data, usize size, struct Mp4Track* track) {
    usize at = 0U;
    while (at + 8U <= size) {
        u32 box_size; usize header;
        const u8* type = data + at + 4U;
        if (!atom(data + at, size - at, &box_size, &header)) break;
        if (type_is(type, "avcC") && box_size - header >= 5U) {
            const u8* config = data + at + header;
            track->info.profile = config[1];
            track->info.compatibility = config[2];
            track->info.level = config[3];
            track->info.nal_length_size = (u8)((config[4] & 3U) + 1U);
            track->avcc = config;
            track->avcc_size = box_size - header;
            return;
        }
        at += box_size;
    }
}

static void parse_esds(const u8* data, usize size, struct Mp4Track* track) {
    usize scan = size >= 4U ? 4U : size;
    while (scan + 2U <= size) {
        usize at;
        usize length = 0U;
        u8 length_bytes = 0U;
        u8 value;
        if (data[scan++] != 0x05U) continue;
        at = scan;
        do {
            if (at >= size || length_bytes++ >= 4U) return;
            value = data[at++];
            length = (length << 7) | (usize)(value & 0x7FU);
        } while (value & 0x80U);
        if (length <= size - at && length >= 2U && length <= 64U &&
            (data[at] >> 3) == 2U) {
            track->audio_config = data + at;
            track->audio_config_size = length;
            track->audio_info.object_type = (u8)(data[at] >> 3);
            return;
        }
    }
}

static void parse_audio_children(const u8* data, usize size,
                                 struct Mp4Track* track) {
    usize at = 0U;
    while (at + 8U <= size) {
        u32 box_size; usize header;
        const u8* type = data + at + 4U;
        if (!atom(data + at, size - at, &box_size, &header)) return;
        if (type_is(type, "esds")) {
            parse_esds(data + at + header, box_size - header, track);
        } else if (type_is(type, "wave")) {
            /* QuickTime v1 audio descriptions wrap esds in a wave atom. */
            usize child = header;
            while (child + 8U <= box_size) {
                u32 n; usize h;
                if (!atom(data + at + child, box_size - child, &n, &h)) break;
                if (type_is(data + at + child + 4U, "esds"))
                    parse_esds(data + at + child + h, n - h, track);
                child += n;
            }
        }
        at += box_size;
    }
}

static void parse_stsd(const u8* data, usize size, struct Mp4Track* track) {
    usize at = 8U;
    u32 entries;
    u32 index;
    if (size < 8U) return;
    entries = read_be32(data + 4U);
    for (index = 0U; index < entries && at + 8U <= size; index++) {
        u32 entry_size; usize header;
        const u8* type = data + at + 4U;
        usize payload_size;
        if (!atom(data + at, size - at, &entry_size, &header)) return;
        const u8* payload = data + at + header;
        payload_size = entry_size - header;
        if (type_is(type, "avc1") || type_is(type, "avc3")) {
            copy_codec(track->info.codec, type);
            track->has_codec = 1;
            if (payload_size >= 28U) {
                track->info.width = read_be16(payload + 24U);
                track->info.height = read_be16(payload + 26U);
            }
            if (payload_size > 78U) parse_avcc(payload + 78U, payload_size - 78U, track);
        } else if (type_is(type, "mp4a")) {
            copy_codec(track->audio_info.codec, type);
            track->has_codec = 1;
            if (payload_size >= 28U) {
                track->audio_info.channels = (u8)read_be16(payload + 16U);
                track->audio_info.bits_per_sample = (u8)read_be16(payload + 18U);
                track->audio_info.sample_rate = read_be32(payload + 24U) >> 16;
                usize children = read_be16(payload + 8U) == 1U ? 44U : 28U;
                if (payload_size >= children)
                    parse_audio_children(payload + children, payload_size - children, track);
            }
        }
        at += entry_size;
    }
}

static void parse_track_boxes(const u8* data, usize size, u32 depth,
                              struct Mp4Track* track) {
    usize at = 0U;
    if (depth > MP4_MAX_DEPTH) return;
    while (at + 8U <= size) {
        u32 box_size;
        const u8* type = data + at + 4U;
        const u8* payload;
        usize payload_size;
        usize header = 8U;
        if (!atom(data + at, size - at, &box_size, &header)) return;
        payload = data + at + header;
        payload_size = box_size - header;
        if (type_is(type, "tkhd") && payload_size >= 24U) {
            u8 version = payload[0];
            usize id_at = version == 1U ? 20U : 12U;
            if (payload_size >= id_at + 4U) track->info.track_id = read_be32(payload + id_at);
            track->audio_info.track_id = track->info.track_id;
            if (payload_size >= 8U) {
                track->info.width = read_be32(payload + payload_size - 8U) >> 16;
                track->info.height = read_be32(payload + payload_size - 4U) >> 16;
            }
        } else if (type_is(type, "mdhd") && payload_size >= 20U) {
            u8 version = payload[0];
            usize timescale_at = version == 1U ? 20U : 12U;
            usize required = version == 1U ? timescale_at + 12U :
                                             timescale_at + 8U;
            if (payload_size >= required) {
                track->info.timescale = read_be32(payload + timescale_at);
                track->info.duration = version == 1U ?
                    read_be32(payload + timescale_at + 8U) :
                    read_be32(payload + timescale_at + 4U);
                track->audio_info.timescale = track->info.timescale;
                track->audio_info.duration = track->info.duration;
            }
        } else if (type_is(type, "hdlr") && payload_size >= 12U) {
            if (type_is(payload + 8U, "vide")) track->is_video = 1;
            if (type_is(payload + 8U, "soun")) track->is_audio = 1;
        } else if (type_is(type, "stsd")) {
            parse_stsd(payload, payload_size, track);
        } else if (type_is(type, "stsz") && payload_size >= 12U) {
            track->info.sample_count = read_be32(payload + 8U);
            track->audio_info.sample_count = track->info.sample_count;
            track->stsz = payload;
            track->stsz_size = payload_size;
        } else if (type_is(type, "stco") && payload_size >= 8U) {
            track->stco = payload;
            track->stco_size = payload_size;
        } else if (type_is(type, "co64") && payload_size >= 8U) {
            track->co64 = payload;
            track->co64_size = payload_size;
        } else if (type_is(type, "stsc") && payload_size >= 8U) {
            track->stsc = payload;
            track->stsc_size = payload_size;
        } else if (type_is(type, "stts") && payload_size >= 8U) {
            track->stts = payload;
            track->stts_size = payload_size;
        } else if (type_is(type, "stss") && payload_size >= 8U) {
            track->stss = payload;
            track->stss_size = payload_size;
        } else if (container_type(type)) {
            usize skip = type_is(type, "meta") ? 4U : 0U;
            if (payload_size >= skip) {
                parse_track_boxes(payload + skip, payload_size - skip, depth + 1U, track);
            }
        }
        at += box_size;
    }
}

static int inspect_moov(const u8* data, usize size, struct Mp4Track* out) {
    usize at = 0U;
    while (at + 8U <= size) {
        u32 box_size; usize header;
        const u8* type = data + at + 4U;
        if (!atom(data + at, size - at, &box_size, &header)) return 0;
        if (type_is(type, "trak")) {
            struct Mp4Track track;
            memory_zero(&track, sizeof(track));
            parse_track_boxes(data + at + header, box_size - header, 0U, &track);
            if (track.is_video && track.has_codec && track.avcc) {
                *out = track;
                return 1;
            }
        }
        at += box_size;
    }
    return 0;
}

static int inspect_moov_audio(const u8* data, usize size,
                              struct Mp4Track* out) {
    usize at = 0U;
    while (at + 8U <= size) {
        u32 box_size; usize header;
        const u8* type = data + at + 4U;
        if (!atom(data + at, size - at, &box_size, &header)) return 0;
        if (type_is(type, "trak")) {
            struct Mp4Track track;
            memory_zero(&track, sizeof(track));
            parse_track_boxes(data + at + header, box_size - header, 0U, &track);
            if (track.is_audio && track.has_codec) {
                *out = track;
                return 1;
            }
        }
        at += box_size;
    }
    return 0;
}

static int find_video_track(const u8* data, usize size, struct Mp4Track* out) {
    usize at = 0U;
    if (!data || !out || !mp4_probe_impl(data, size)) return 0;
    while (at + 8U <= size) {
        u32 box_size; usize header;
        const u8* type = data + at + 4U;
        if (!atom(data + at, size - at, &box_size, &header)) return 0;
        if (type_is(type, "moov") &&
            inspect_moov(data + at + header, box_size - header, out)) return 1;
        at += box_size;
    }
    return 0;
}

static int find_audio_track(const u8* data, usize size, struct Mp4Track* out) {
    usize at = 0U;
    if (!data || !out || !mp4_probe_impl(data, size)) return 0;
    while (at + 8U <= size) {
        u32 box_size; usize header;
        const u8* type = data + at + 4U;
        if (!atom(data + at, size - at, &box_size, &header)) return 0;
        if (type_is(type, "moov") &&
            inspect_moov_audio(data + at + header, box_size - header, out)) return 1;
        at += box_size;
    }
    return 0;
}

static int sample_size_at(const struct Mp4Track* track, u32 index,
                          u32* out_size) {
    u32 fixed;
    u32 count;
    if (!track || !track->stsz || track->stsz_size < 12U || !out_size) return 0;
    fixed = read_be32(track->stsz + 4U);
    count = read_be32(track->stsz + 8U);
    if (index >= count) return 0;
    if (fixed != 0U) {
        *out_size = fixed;
        return 1;
    }
    if (!table_fits(track->stsz_size, 12U, count, 4U)) return 0;
    *out_size = read_be32(track->stsz + 12U + (usize)index * 4U);
    return *out_size != 0U;
}

static int sample_timing_at(const struct Mp4Track* track, u32 index,
                            u32* out_duration, u32* out_decode_time) {
    u32 entries;
    u32 entry;
    u32 sample = 0U;
    u32 decode_time = 0U;
    if (!track || !track->stts || track->stts_size < 8U) return 0;
    entries = read_be32(track->stts + 4U);
    if (!table_fits(track->stts_size, 8U, entries, 8U)) return 0;
    for (entry = 0U; entry < entries; entry++) {
        u32 count = read_be32(track->stts + 8U + (usize)entry * 8U);
        u32 duration = read_be32(track->stts + 12U + (usize)entry * 8U);
        if (index - sample < count && index >= sample) {
            *out_duration = duration;
            *out_decode_time = decode_time + (index - sample) * duration;
            return 1;
        }
        sample += count;
        decode_time += count * duration;
    }
    return 0;
}

static int sample_is_keyframe(const struct Mp4Track* track, u32 index) {
    u32 entries;
    u32 entry;
    if (!track->stss) return 1;
    if (track->stss_size < 8U) return 0;
    entries = read_be32(track->stss + 4U);
    if (!table_fits(track->stss_size, 8U, entries, 4U)) return 0;
    for (entry = 0U; entry < entries; entry++) {
        if (read_be32(track->stss + 8U + (usize)entry * 4U) == index + 1U) {
            return 1;
        }
    }
    return 0;
}

static int chunk_offset_at(const struct Mp4Track* track, u32 index,
                           u32* out_offset, u32* out_count) {
    if (track->stco && track->stco_size >= 8U) {
        u32 count = read_be32(track->stco + 4U);
        if (!table_fits(track->stco_size, 8U, count, 4U) || index >= count) return 0;
        *out_offset = read_be32(track->stco + 8U + (usize)index * 4U);
        *out_count = count;
        return 1;
    }
    if (track->co64 && track->co64_size >= 8U) {
        u32 count = read_be32(track->co64 + 4U);
        const u8* value;
        if (!table_fits(track->co64_size, 8U, count, 8U) || index >= count) return 0;
        value = track->co64 + 8U + (usize)index * 8U;
        if (read_be32(value) != 0U) return 0;
        *out_offset = read_be32(value + 4U);
        *out_count = count;
        return 1;
    }
    return 0;
}

static int locate_sample(const struct Mp4Track* track, u32 wanted,
                         u32* out_offset, u32* out_size) {
    u32 entries;
    u32 chunk_count;
    u32 ignored_offset;
    u32 chunk;
    u32 sample = 0U;
    u32 stsc_entry = 0U;
    if (!track || !track->stsc || track->stsc_size < 20U ||
        !chunk_offset_at(track, 0U, &ignored_offset, &chunk_count)) return 0;
    entries = read_be32(track->stsc + 4U);
    if (entries == 0U || !table_fits(track->stsc_size, 8U, entries, 12U)) return 0;
    for (chunk = 1U; chunk <= chunk_count; chunk++) {
        u32 samples_per_chunk;
        u32 chunk_offset;
        u32 ignored_count;
        while (stsc_entry + 1U < entries &&
               read_be32(track->stsc + 8U + (usize)(stsc_entry + 1U) * 12U) <= chunk) {
            stsc_entry++;
        }
        samples_per_chunk = read_be32(track->stsc + 12U + (usize)stsc_entry * 12U);
        if (samples_per_chunk == 0U ||
            !chunk_offset_at(track, chunk - 1U, &chunk_offset, &ignored_count)) return 0;
        if (wanted >= sample && wanted - sample < samples_per_chunk) {
            u32 local;
            for (local = 0U; local < wanted - sample; local++) {
                u32 prior_size;
                if (!sample_size_at(track, sample + local, &prior_size) ||
                    chunk_offset > 0xFFFFFFFFU - prior_size) return 0;
                chunk_offset += prior_size;
            }
            if (!sample_size_at(track, wanted, out_size)) return 0;
            *out_offset = chunk_offset;
            return 1;
        }
        sample += samples_per_chunk;
    }
    return 0;
}

static void find_fragment_defaults(const u8* data, usize size, u32 track_id,
                                   struct Mp4FragmentDefaults* out) {
    usize root_at = 0U;
    memory_zero(out, sizeof(*out));
    while (root_at + 8U <= size) {
        u32 root_size = read_be32(data + root_at);
        const u8* root_type = data + root_at + 4U;
        usize moov_at;
        if (root_size == 0U) root_size = (u32)(size - root_at);
        if (root_size < 8U || root_size > size - root_at) return;
        if (!type_is(root_type, "moov")) {
            root_at += root_size;
            continue;
        }
        moov_at = root_at + 8U;
        while (moov_at + 8U <= root_at + root_size) {
            u32 moov_size = read_be32(data + moov_at);
            const u8* moov_type = data + moov_at + 4U;
            usize mvex_at;
            if (moov_size < 8U || moov_size > root_at + root_size - moov_at) return;
            if (!type_is(moov_type, "mvex")) {
                moov_at += moov_size;
                continue;
            }
            mvex_at = moov_at + 8U;
            while (mvex_at + 8U <= moov_at + moov_size) {
                u32 child_size = read_be32(data + mvex_at);
                const u8* child_type = data + mvex_at + 4U;
                const u8* payload = data + mvex_at + 8U;
                usize payload_size;
                if (child_size < 8U ||
                    child_size > moov_at + moov_size - mvex_at) return;
                payload_size = child_size - 8U;
                if (type_is(child_type, "trex") && payload_size >= 24U &&
                    read_be32(payload + 4U) == track_id) {
                    out->duration = read_be32(payload + 12U);
                    out->size = read_be32(payload + 16U);
                    out->flags = read_be32(payload + 20U);
                    return;
                }
                mvex_at += child_size;
            }
            return;
        }
        return;
    }
}

static int parse_fragment_context(const u8* traf, usize traf_size,
                                  u32 moof_offset,
                                  const struct Mp4FragmentDefaults* defaults,
                                  struct Mp4FragmentContext* out) {
    usize at = 0U;
    memory_zero(out, sizeof(*out));
    out->base_offset = moof_offset;
    out->default_duration = defaults->duration;
    out->default_size = defaults->size;
    out->default_flags = defaults->flags;
    while (at + 8U <= traf_size) {
        u32 box_size = read_be32(traf + at);
        const u8* type = traf + at + 4U;
        const u8* payload = traf + at + 8U;
        usize payload_size;
        if (box_size < 8U || box_size > traf_size - at) return 0;
        payload_size = box_size - 8U;
        if (type_is(type, "tfhd") && payload_size >= 8U) {
            u32 flags = read_be32(payload) & 0x00FFFFFFU;
            usize field = 8U;
            out->track_id = read_be32(payload + 4U);
            if (flags & 0x000001U) {
                if (field + 8U > payload_size || read_be32(payload + field) != 0U) return 0;
                out->base_offset = read_be32(payload + field + 4U);
                field += 8U;
            }
            if (flags & 0x000002U) {
                if (field + 4U > payload_size) return 0;
                field += 4U;
            }
            if (flags & 0x000008U) {
                if (field + 4U > payload_size) return 0;
                out->default_duration = read_be32(payload + field);
                field += 4U;
            }
            if (flags & 0x000010U) {
                if (field + 4U > payload_size) return 0;
                out->default_size = read_be32(payload + field);
                field += 4U;
            }
            if (flags & 0x000020U) {
                if (field + 4U > payload_size) return 0;
                out->default_flags = read_be32(payload + field);
            }
        } else if (type_is(type, "tfdt") && payload_size >= 8U) {
            if (payload[0] == 1U) {
                if (payload_size < 12U || read_be32(payload + 4U) != 0U) return 0;
                out->decode_time = read_be32(payload + 8U);
            } else {
                out->decode_time = read_be32(payload + 4U);
            }
        }
        at += box_size;
    }
    return out->track_id != 0U;
}

static int add_signed_offset(u32 base, u32 encoded, u32* out) {
    if (encoded & 0x80000000U) {
        u32 magnitude = (~encoded) + 1U;
        if (magnitude > base) return 0;
        *out = base - magnitude;
    } else {
        if (base > 0xFFFFFFFFU - encoded) return 0;
        *out = base + encoded;
    }
    return 1;
}

static int inspect_fragment_truns(const u8* traf, usize traf_size,
                                  const struct Mp4FragmentContext* context,
                                  u32 wanted, u32* seen,
                                  struct Mp4FragmentSample* out_sample,
                                  u32* out_end_time) {
    usize at = 0U;
    u32 decode_time = context->decode_time;
    u32 prior_data_end = 0U;
    while (at + 8U <= traf_size) {
        u32 box_size = read_be32(traf + at);
        const u8* type = traf + at + 4U;
        const u8* payload = traf + at + 8U;
        usize payload_size;
        if (box_size < 8U || box_size > traf_size - at) return 0;
        payload_size = box_size - 8U;
        if (type_is(type, "trun") && payload_size >= 8U) {
            u32 flags = read_be32(payload) & 0x00FFFFFFU;
            u32 count = read_be32(payload + 4U);
            usize field = 8U;
            u32 data_offset = prior_data_end ? prior_data_end : context->base_offset;
            u32 first_flags = context->default_flags;
            u32 index;
            if (flags & 0x000001U) {
                if (field + 4U > payload_size ||
                    !add_signed_offset(context->base_offset,
                                       read_be32(payload + field),
                                       &data_offset)) return 0;
                field += 4U;
            }
            if (flags & 0x000004U) {
                if (field + 4U > payload_size) return 0;
                first_flags = read_be32(payload + field);
                field += 4U;
            }
            for (index = 0U; index < count; index++) {
                u32 duration = context->default_duration;
                u32 sample_size = context->default_size;
                u32 sample_flags = index == 0U ? first_flags :
                                                     context->default_flags;
                if (flags & 0x000100U) {
                    if (field + 4U > payload_size) return 0;
                    duration = read_be32(payload + field);
                    field += 4U;
                }
                if (flags & 0x000200U) {
                    if (field + 4U > payload_size) return 0;
                    sample_size = read_be32(payload + field);
                    field += 4U;
                }
                if (flags & 0x000400U) {
                    if (field + 4U > payload_size) return 0;
                    sample_flags = read_be32(payload + field);
                    field += 4U;
                }
                if (flags & 0x000800U) {
                    if (field + 4U > payload_size) return 0;
                    field += 4U;
                }
                if (!duration || !sample_size ||
                    data_offset > 0xFFFFFFFFU - sample_size ||
                    decode_time > 0xFFFFFFFFU - duration) return 0;
                if (out_sample && *seen == wanted) {
                    out_sample->offset = data_offset;
                    out_sample->size = sample_size;
                    out_sample->duration = duration;
                    out_sample->decode_time = decode_time;
                    out_sample->flags = sample_flags;
                    return 2;
                }
                data_offset += sample_size;
                decode_time += duration;
                (*seen)++;
            }
            prior_data_end = data_offset;
        }
        at += box_size;
    }
    if (decode_time > *out_end_time) *out_end_time = decode_time;
    return 1;
}

static int fragment_track_scan(const u8* data, usize size, u32 track_id,
                               u32 wanted, u32* out_count,
                               u32* out_duration,
                               struct Mp4FragmentSample* out_sample) {
    struct Mp4FragmentDefaults defaults;
    usize root_at = 0U;
    u32 seen = 0U;
    u32 end_time = 0U;
    find_fragment_defaults(data, size, track_id, &defaults);
    while (root_at + 8U <= size) {
        u32 root_size = read_be32(data + root_at);
        const u8* root_type = data + root_at + 4U;
        usize moof_end;
        usize child_at;
        if (root_size == 0U) root_size = (u32)(size - root_at);
        if (root_size < 8U || root_size > size - root_at) break;
        if (!type_is(root_type, "moof")) {
            root_at += root_size;
            continue;
        }
        moof_end = root_at + root_size;
        child_at = root_at + 8U;
        while (child_at + 8U <= moof_end) {
            u32 child_size = read_be32(data + child_at);
            const u8* child_type = data + child_at + 4U;
            if (child_size < 8U || child_size > moof_end - child_at) break;
            if (type_is(child_type, "traf")) {
                const u8* traf = data + child_at + 8U;
                usize traf_size = child_size - 8U;
                struct Mp4FragmentContext context;
                if (parse_fragment_context(traf, traf_size, (u32)root_at,
                                           &defaults, &context) &&
                    context.track_id == track_id) {
                    int result = inspect_fragment_truns(
                        traf, traf_size, &context, wanted, &seen,
                        out_sample, &end_time);
                    if (result == 2) return 1;
                    if (!result) return 0;
                }
            }
            child_at += child_size;
        }
        root_at += root_size;
    }
    if (out_count) *out_count = seen;
    if (out_duration) *out_duration = end_time;
    return out_sample ? 0 : seen != 0U;
}

int mp4_media_api_impl(void) {
    return SDOS_MP4_LIB_API;
}

int mp4_probe_impl(const u8* data, usize size) {
    usize at = 0U;
    if (!data || size < 12U) return 0;
    while (at + 8U <= size && at < 4096U) {
        u32 box_size; usize header;
        if (!atom(data + at, size - at, &box_size, &header)) return 0;
        if (type_is(data + at + 4U, "ftyp") || type_is(data + at + 4U, "moov")) return 1;
        at += box_size;
    }
    return 0;
}

int mp4_get_video_info_impl(const u8* data, usize size,
                            struct Mp4VideoInfo* out) {
    struct Mp4Track track;
    if (!out) return -1;
    memory_zero(out, sizeof(*out));
    memory_zero(&track, sizeof(track));
    if (!mp4_probe_impl(data, size)) return -2;
    if (!find_video_track(data, size, &track)) return -4;
    *out = track.info;
    if (out->sample_count == 0U) {
        u32 count = 0U;
        u32 duration = 0U;
        if (fragment_track_scan(data, size, out->track_id, 0U,
                                &count, &duration, 0)) {
            out->sample_count = count;
            out->duration = duration;
            out->fragmented = 1U;
        }
    }
    return 0;
}

int mp4_get_audio_info_impl(const u8* data, usize size,
                            struct Mp4AudioInfo* out) {
    struct Mp4Track track;
    if (!out) return -1;
    memory_zero(out, sizeof(*out));
    memory_zero(&track, sizeof(track));
    if (!mp4_probe_impl(data, size)) return -2;
    if (!find_audio_track(data, size, &track)) return -4;
    *out = track.audio_info;
    if (out->sample_count == 0U) {
        u32 count = 0U;
        u32 duration = 0U;
        if (fragment_track_scan(data, size, out->track_id, 0U,
                                &count, &duration, 0)) {
            out->sample_count = count;
            out->duration = duration;
            out->fragmented = 1U;
        }
    }
    return 0;
}

int mp4_get_audio_config_impl(const u8* data, usize size, u8* out,
                              usize capacity, usize* out_size) {
    struct Mp4Track track;
    usize i;
    if (!out_size) return -1;
    *out_size = 0U;
    memory_zero(&track, sizeof(track));
    if (!find_audio_track(data, size, &track) || !track.audio_config ||
        track.audio_config_size < 2U) return -2;
    *out_size = track.audio_config_size;
    if (!out) return 0;
    if (capacity < track.audio_config_size) return -3;
    for (i = 0U; i < track.audio_config_size; i++) {
        out[i] = track.audio_config[i];
    }
    return 0;
}

int mp4_get_avc_config_impl(const u8* data, usize size, u8* out,
                            usize capacity, usize* out_size) {
    struct Mp4Track track;
    const u8* config;
    usize at;
    usize required = 0U;
    u8 sps_count;
    u8 pps_count;
    u32 i;
    memory_zero(&track, sizeof(track));
    if (!out_size) return -1;
    *out_size = 0U;
    if (!find_video_track(data, size, &track) || !track.avcc ||
        track.avcc_size < 7U || track.avcc[0] != 1U) return -2;
    config = track.avcc;
    at = 6U;
    sps_count = (u8)(config[5] & 31U);
    for (i = 0U; i < sps_count; i++) {
        u16 nal_size;
        if (at + 2U > track.avcc_size) return -3;
        nal_size = read_be16(config + at);
        at += 2U;
        if (nal_size == 0U || at + nal_size > track.avcc_size) return -3;
        if (required > 0xFFFFFFFFU - (usize)nal_size - 4U) return -3;
        required += (usize)nal_size + 4U;
        at += nal_size;
    }
    if (at >= track.avcc_size) return -3;
    pps_count = config[at++];
    for (i = 0U; i < pps_count; i++) {
        u16 nal_size;
        if (at + 2U > track.avcc_size) return -3;
        nal_size = read_be16(config + at);
        at += 2U;
        if (nal_size == 0U || at + nal_size > track.avcc_size) return -3;
        required += (usize)nal_size + 4U;
        at += nal_size;
    }
    *out_size = required;
    if (!out) return 0;
    if (capacity < required) return -5;
    at = 6U;
    required = 0U;
    for (i = 0U; i < sps_count; i++) {
        u16 nal_size = read_be16(config + at);
        usize n;
        at += 2U;
        out[required++] = 0U; out[required++] = 0U;
        out[required++] = 0U; out[required++] = 1U;
        for (n = 0U; n < nal_size; n++) out[required++] = config[at + n];
        at += nal_size;
    }
    pps_count = config[at++];
    for (i = 0U; i < pps_count; i++) {
        u16 nal_size = read_be16(config + at);
        usize n;
        at += 2U;
        out[required++] = 0U; out[required++] = 0U;
        out[required++] = 0U; out[required++] = 1U;
        for (n = 0U; n < nal_size; n++) out[required++] = config[at + n];
        at += nal_size;
    }
    *out_size = required;
    return 0;
}

int mp4_get_video_sample_impl(const u8* data, usize size, u32 index,
                              struct Mp4VideoSample* out) {
    struct Mp4Track track;
    u32 offset;
    u32 sample_size;
    memory_zero(&track, sizeof(track));
    if (!out) return -1;
    memory_zero(out, sizeof(*out));
    if (!find_video_track(data, size, &track)) return -2;
    if (track.info.sample_count == 0U) {
        struct Mp4FragmentSample sample;
        if (!fragment_track_scan(data, size, track.info.track_id, index,
                                 0, 0, &sample)) return -3;
        if ((usize)sample.offset > size ||
            (usize)sample.size > size - (usize)sample.offset) return -4;
        out->offset = sample.offset;
        out->size = sample.size;
        out->duration = sample.duration;
        out->decode_time = sample.decode_time;
        out->index = index;
        out->keyframe = (sample.flags & 0x00010000U) == 0U;
        return 0;
    }
    if (index >= track.info.sample_count ||
        !locate_sample(&track, index, &offset, &sample_size)) return -3;
    if ((usize)offset > size || (usize)sample_size > size - (usize)offset) return -4;
    out->offset = offset;
    out->size = sample_size;
    out->index = index;
    out->keyframe = sample_is_keyframe(&track, index);
    if (!sample_timing_at(&track, index, &out->duration, &out->decode_time)) {
        out->duration = 1U;
        out->decode_time = index;
    }
    return 0;
}

int mp4_get_audio_sample_impl(const u8* data, usize size, u32 index,
                              struct Mp4AudioSample* out) {
    struct Mp4Track track;
    u32 offset;
    u32 sample_size;
    memory_zero(&track, sizeof(track));
    if (!out) return -1;
    memory_zero(out, sizeof(*out));
    if (!find_audio_track(data, size, &track)) return -2;
    if (track.audio_info.sample_count == 0U) {
        struct Mp4FragmentSample sample;
        if (!fragment_track_scan(data, size, track.audio_info.track_id, index,
                                 0, 0, &sample)) return -3;
        out->offset = sample.offset;
        out->size = sample.size;
        out->duration = sample.duration;
        out->decode_time = sample.decode_time;
        out->index = index;
        if ((usize)sample.offset > size ||
            (usize)sample.size > size - (usize)sample.offset) return -4;
        return 0;
    }
    if (index >= track.audio_info.sample_count ||
        !locate_sample(&track, index, &offset, &sample_size)) return -3;
    out->offset = offset;
    out->size = sample_size;
    out->index = index;
    if (!sample_timing_at(&track, index, &out->duration, &out->decode_time)) {
        out->duration = 1U;
        out->decode_time = index;
    }
    if ((usize)offset > size || (usize)sample_size > size - (usize)offset) return -4;
    return 0;
}

/* Keep only container metadata. In particular, never retain an mdat here. */
struct StreamFragment {
    struct StreamFragment* next;
    u32 offset, size, video_first, audio_first, video_count, audio_count;
    u8 data[];
};
struct Mp4Stream {
    const struct KernelApi* api;
    u8* moov;
    usize moov_size, metadata_bytes;
    struct Mp4Track video, audio;
    struct Mp4VideoInfo vi;
    struct Mp4AudioInfo ai;
    struct StreamFragment *first, *last;
};

static void* stream_create(const struct KernelApi* api) {
    if (!api || !api->mem_alloc || !api->mem_free) return 0;
    struct Mp4Stream* s=api->mem_alloc(sizeof(*s));
    if (s) { memory_zero(s,sizeof(*s)); s->api=api; }
    return s;
}
static void stream_destroy(void* ctx) {
    struct Mp4Stream* s=ctx;
    if (!s) return;
    while(s->first) {
        struct StreamFragment* f=s->first;
        s->first=f->next; s->api->mem_free(f);
    }
    if(s->moov) s->api->mem_free(s->moov);
    s->api->mem_free(s);
}
static int stream_fragment_scan(struct Mp4Stream* s,struct StreamFragment* f,
                                int audio,u32 wanted,u32* count,u32* duration,
                                struct Mp4FragmentSample* sample) {
    struct Mp4FragmentDefaults defaults;
    u32 track=audio?s->ai.track_id:s->vi.track_id, seen=0U,end=0U;
    usize at=8U;
    if(!track) { if(count)*count=0U; return 1; }
    find_fragment_defaults(s->moov,s->moov_size,track,&defaults);
    while(at+8U<=f->size) {
        u32 size=read_be32(f->data+at);
        if(size<8U || size>f->size-at) return 0;
        if(type_is(f->data+at+4U,"traf")) {
            struct Mp4FragmentContext context;
            if(!parse_fragment_context(f->data+at+8U,size-8U,f->offset,&defaults,&context)) return 0;
            if(context.track_id==track) {
                int rc=inspect_fragment_truns(f->data+at+8U,size-8U,&context,wanted,&seen,sample,&end);
                if(rc==2) return 1;
                if(!rc) return 0;
            }
        }
        at+=size;
    }
    if(count)*count=seen;
    if(duration && end>*duration)*duration=end;
    return sample?0:1;
}
static int stream_box(void* ctx,u32 offset,const u8* data,usize size) {
    struct Mp4Stream* s=ctx;
    u32 box_size; usize header;
    if(!s || !data || !atom(data,size,&box_size,&header) || box_size!=size || size>32U*1024U*1024U) return -1;
    if(type_is(data+4U,"moov")) {
        if(s->moov) return 0;
        s->moov=s->api->mem_alloc(size);
        if(!s->moov) return -2;
        for(usize i=0;i<size;i++) {
            s->moov[i]=data[i];
            if((i & 65535U)==65535U && s->api->yield)s->api->yield();
        }
        s->moov_size=size;s->metadata_bytes=size;
        if(!find_video_track(s->moov,size,&s->video)) {
            s->api->mem_free(s->moov); s->moov=0; s->moov_size=s->metadata_bytes=0;
            memory_zero(&s->video,sizeof(s->video)); return -1;
        }
        (void)find_audio_track(s->moov,size,&s->audio);
        s->vi=s->video.info;s->ai=s->audio.audio_info;
        s->vi.fragmented=s->vi.sample_count==0U;
        s->ai.fragmented=s->ai.track_id && s->ai.sample_count==0U;
        return 0;
    }
    if(!type_is(data+4U,"moof"))return 0;
    if(header!=8U)return -1; /* Fragment indexing still uses 8-byte moof headers. */
    if(!s->moov)return -1;
    if(s->last && offset<=s->last->offset)return 0; /* Re-reading an old seek range. */
    if(size+sizeof(struct StreamFragment)>32U*1024U*1024U-s->metadata_bytes)return -2;
    struct StreamFragment* f=s->api->mem_alloc(sizeof(*f)+size);
    if(!f)return -2;
    memory_zero(f,sizeof(*f));f->offset=offset;f->size=size;
    f->video_first=s->vi.sample_count;f->audio_first=s->ai.sample_count;
    for(usize i=0;i<size;i++)f->data[i]=data[i];
    u32 vd=s->vi.duration,ad=s->ai.duration;
    if(!stream_fragment_scan(s,f,0,0U,&f->video_count,&vd,0) ||
       !stream_fragment_scan(s,f,1,0U,&f->audio_count,&ad,0) ||
       f->video_count>0xffffffffU-s->vi.sample_count ||
       f->audio_count>0xffffffffU-s->ai.sample_count) {
        s->api->mem_free(f);return -1;
    }
    s->vi.sample_count+=f->video_count;s->ai.sample_count+=f->audio_count;
    s->vi.duration=vd;s->ai.duration=ad;
    if(s->last)s->last->next=f;else s->first=f;
    s->last=f;s->metadata_bytes+=sizeof(*f)+size;
    return 0;
}
static int stream_video_info(void* ctx,struct Mp4VideoInfo* out) {
    struct Mp4Stream* s=ctx;
    if(!s || !s->moov || !out || !s->vi.track_id)return -4;
    *out=s->vi;return 0;
}
static int stream_audio_info(void* ctx,struct Mp4AudioInfo* out) {
    struct Mp4Stream* s=ctx;
    if(!s || !s->moov || !out || !s->ai.track_id)return -4;
    *out=s->ai;return 0;
}
static int stream_sample(struct Mp4Stream* s,int audio,u32 index,struct Mp4FragmentSample* out) {
    if(!s || !s->moov)return -4;
    struct Mp4Track* t=audio?&s->audio:&s->video;
    u32 count=audio?s->ai.sample_count:s->vi.sample_count;
    if(index>=count)return -4;
    if(t->info.sample_count) {
        if(!locate_sample(t,index,&out->offset,&out->size) ||
           !sample_timing_at(t,index,&out->duration,&out->decode_time) ||
           out->size>0xffffffffU-out->offset)return -3;
        out->flags=audio || sample_is_keyframe(t,index)?0U:0x10000U;
        return 0;
    }
    for(struct StreamFragment* f=s->first;f;f=f->next) {
        u32 first=audio?f->audio_first:f->video_first;
        u32 n=audio?f->audio_count:f->video_count;
        if(index>=first && index-first<n)
            return stream_fragment_scan(s,f,audio,index-first,0,0,out)?0:-3;
    }
    return -4;
}
static int stream_video_sample(void* ctx,u32 index,struct Mp4VideoSample* out) {
    struct Mp4FragmentSample v;
    if(!out)return -1;
    int rc=stream_sample(ctx,0,index,&v);if(rc)return rc;
    out->offset=v.offset;out->size=v.size;out->duration=v.duration;
    out->decode_time=v.decode_time;out->index=index;out->keyframe=!(v.flags&0x10000U);
    return 0;
}
static int stream_audio_sample(void* ctx,u32 index,struct Mp4AudioSample* out) {
    struct Mp4FragmentSample a;
    if(!out)return -1;
    int rc=stream_sample(ctx,1,index,&a);if(rc)return rc;
    out->offset=a.offset;out->size=a.size;out->duration=a.duration;
    out->decode_time=a.decode_time;out->index=index;return 0;
}
static int stream_config(void* ctx,int audio,u8* out,usize capacity,usize* size) {
    struct Mp4Stream* s=ctx;
    if(!s || !s->moov)return -4;
    return audio?mp4_get_audio_config_impl(s->moov,s->moov_size,out,capacity,size):
                 mp4_get_avc_config_impl(s->moov,s->moov_size,out,capacity,size);
}
const struct Mp4StreamApi* mp4_stream_api_impl(void) {
    static const struct Mp4StreamApi api={1U,stream_create,stream_destroy,stream_box,
        stream_video_info,stream_audio_info,stream_video_sample,stream_audio_sample,stream_config};
    return &api;
}

int mp4_sample_to_annexb_impl(const u8* data, usize size, u8 nal_length_size,
                              u8* out, usize capacity, usize* out_size) {
    usize at = 0U;
    usize required = 0U;
    if (!data || !out_size || nal_length_size < 1U || nal_length_size > 4U) return -1;
    while (at < size) {
        u32 nal_size = 0U;
        u8 i;
        if (size - at < nal_length_size) return -2;
        for (i = 0U; i < nal_length_size; i++) {
            nal_size = (nal_size << 8) | data[at++];
        }
        if (nal_size == 0U || (usize)nal_size > size - at) return -2;
        if (required > 0xFFFFFFFFU - (usize)nal_size - 4U) return -2;
        required += (usize)nal_size + 4U;
        at += nal_size;
    }
    *out_size = required;
    if (!out) return 0;
    if (capacity < required) return -3;
    at = 0U;
    required = 0U;
    while (at < size) {
        u32 nal_size = 0U;
        u8 i;
        usize n;
        for (i = 0U; i < nal_length_size; i++) {
            nal_size = (nal_size << 8) | data[at++];
        }
        out[required++] = 0U; out[required++] = 0U;
        out[required++] = 0U; out[required++] = 1U;
        for (n = 0U; n < nal_size; n++) out[required++] = data[at + n];
        at += nal_size;
    }
    *out_size = required;
    return 0;
}
