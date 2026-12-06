#include "user_api.h"
#include "audio_lib.h"
#include "aac_lib.h"

#define AUDIO_BUFFER_COUNT 32U
#define AUDIO_MAX_FRAMES 1152U

static void print_u32(const struct KernelApi* api, u32 value) {
    char text[11];
    usize count = 0U;
    if (value == 0U) {
        api->put_char('0');
        return;
    }
    while (value && count < sizeof(text)) {
        text[count++] = (char)('0' + value % 10U);
        value /= 10U;
    }
    while (count) api->put_char(text[--count]);
}

static int starts_with(const char* text, const char* prefix) {
    usize i = 0U;
    while (prefix[i]) {
        char a;
        char b;
        if (!text) return 0;
        a = text[i];
        b = prefix[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - ('a' - 'A'));
        if (b >= 'a' && b <= 'z') b = (char)(b - ('a' - 'A'));
        if (a != b) return 0;
        i++;
    }
    return 1;
}

static int ends_with(const char* text, const char* suffix) {
    usize text_length = 0U;
    usize suffix_length = 0U;
    usize i;
    if (!text || !suffix) return 0;
    while (text[text_length]) text_length++;
    while (suffix[suffix_length]) suffix_length++;
    if (suffix_length > text_length) return 0;
    for (i = 0U; i < suffix_length; i++) {
        char a = text[text_length - suffix_length + i];
        char b = suffix[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - ('a' - 'A'));
        if (b >= 'a' && b <= 'z') b = (char)(b - ('a' - 'A'));
        if (a != b) return 0;
    }
    return 1;
}

static void show_drivers(const struct KernelApi* api) {
    usize i;
    usize count;
    struct AudioInfo info;
    if (!api->audio_refresh || !api->audio_get_count || !api->audio_get_info) {
        api->print("Audio API unavailable.\n");
        return;
    }
    api->audio_refresh();
    count = api->audio_get_count();
    if (!count) {
        api->print("No loadable audio drivers.\n");
        return;
    }
    for (i = 0U; i < count; i++) {
        if (api->audio_get_info(i, &info) != 0) continue;
        api->print(info.name);
        if (info.active) api->print(" [active]");
        if (!info.available) api->print(" [unavailable]");
        api->print(" -> ");
        api->print(info.driver_path);
        api->print("\n");
        int handle=api->lib_open(info.driver_path);
        if(handle>0) {
            const char* (*debug)(void)=(const char* (*)(void))api->lib_get_export(handle,"audio_debug");
            if(debug) { api->print("  "); api->print(debug()); api->print("\n"); }
            api->lib_close(handle);
        }
    }
}

static int decode_stream(int codec, void* decode_function, void* decoder,
                         short* pcm, usize* frames, u32* rate,
                         u8* channels) {
    if (codec == 1) {
        return ((mp3_decoder_decode_fn)decode_function)(
            decoder, pcm, AUDIO_MAX_FRAMES, frames, rate, channels);
    }
    return ((aac_decoder_decode_fn)decode_function)(
        decoder, 0, 0U, pcm, AUDIO_MAX_FRAMES, frames, rate, channels);
}

static void show_open_error(const struct KernelApi* api, int error) {
    api->print("PCM audio open failed (code -");
    print_u32(api, error < 0 ? (u32)(-error) : (u32)error);
    api->print(").\n");
    if (!api->audio_get_count || !api->audio_get_info) return;
    for (usize i=0; i<api->audio_get_count(); i++) {
        struct AudioInfo info;
        if (api->audio_get_info(i,&info)!=0 || !info.active) continue;
        api->print("Driver: "); api->print(info.name); api->print("\n");
        int handle=api->lib_open(info.driver_path);
        if (handle>0) {
            const char* (*debug)(void)=(const char* (*)(void))api->lib_get_export(handle,"audio_debug");
            if(debug){api->print(debug());api->print("\n");}
            api->lib_close(handle);
        }
    }
}

static int play_buffered(const struct KernelApi* api, int codec,
                         void* decode_function, void* decoder) {
    short (*pcm)[AUDIO_MAX_FRAMES * 2U] = api->mem_alloc(
        AUDIO_BUFFER_COUNT * AUDIO_MAX_FRAMES * 2U * sizeof(short));
    usize frames[AUDIO_BUFFER_COUNT];
    usize ready = 0U;
    usize slot = 0U;
    int ended = 0;
    int cancelled = 0;
    int status=0;
    if (!pcm) return -1;
    while (ready < AUDIO_BUFFER_COUNT) {
        u32 rate = 0U;
        u8 channels = 0U;
        int result = decode_stream(codec, decode_function, decoder,
                                   pcm[ready], &frames[ready], &rate,
                                   &channels);
        if (result < 0) {status=-1; goto finish;}
        if (result == 0) {
            ended = 1;
            break;
        }
        ready++;
    }
    api->print("Playing with 32-frame prebuffer; press Q to stop.\n");
    for (slot = 0U; slot < ready; slot++) {
        if (api->audio_write(pcm[slot], frames[slot]) < 0) {status=-2; goto finish;}
    }
    slot = 0U;
    while (!ended) {
        u32 rate = 0U;
        u8 channels = 0U;
        int result;
        char key;
        if (api->audio_poll) api->audio_poll();
        key = api->read_char_nonblock ? api->read_char_nonblock() : 0;
        if (key == 'q' || key == 'Q' || key == 27) {
            cancelled = 1;
            break;
        }
        result = decode_stream(codec, decode_function, decoder, pcm[slot],
                               &frames[slot], &rate, &channels);
        if (result < 0) {status=-1; goto finish;}
        if (result == 0) {
            ended = 1;
            break;
        }
        if (api->audio_write(pcm[slot], frames[slot]) < 0) {status=-2; goto finish;}
        slot = (slot + 1U) % AUDIO_BUFFER_COUNT;
    }
    status=cancelled ? 1 : 0;
    if (!cancelled && api->audio_drain && api->audio_drain() != 0) status=-2;
finish:
    api->mem_free(pcm);
    return status;
}

void app_main(const struct KernelApi* api) {
    const char* args;
    const char* path;
    int handle = -1;
    int codec = 0;
    mp3_file_probe_fn probe = 0;
    mp3_file_decoder_create_fn create = 0;
    mp3_decoder_decode_fn decode = 0;
    mp3_decoder_destroy_fn destroy = 0;
    struct Mp3StreamInfo info;
    aac_file_probe_fn aac_probe = 0;
    aac_file_decoder_create_fn aac_create = 0;
    aac_decoder_decode_fn aac_decode = 0;
    aac_decoder_destroy_fn aac_destroy = 0;
    struct AacStreamInfo aac_info;
    void* decoder;
    void* decode_function;
    void* destroy_function;
    int play;
    if (!api) return;
    args = api->get_command_line ? api->get_command_line() : 0;
    if (!args || !args[0]) {
        api->print("AUDIO PLAY <file.mp3|file.aac>\n"
                   "AUDIO INFO <file.mp3|file.aac>\nAUDIO DRIVERS\nAUDIO TEST\n");
        return;
    }
    if (starts_with(args, "DRIVERS")) {
        show_drivers(api);
        return;
    }
    if(starts_with(args,"TEST")) {
        short tone[1024*2];
        int open_error=api->audio_open?api->audio_open(48000,2,16):-1;
        if(open_error!=0) {
            show_open_error(api,open_error);return;
        }
        api->print("Playing a quiet 1-second test tone...\n");
        u32 phase=0;
        int failed=0;
        for(u32 at=0;at<48000 && !failed;at+=1024) {
            u32 n=48000-at; if(n>1024) n=1024;
            for(u32 i=0;i<n;i++) { phase=(phase+440)%48000; short s=phase<24000?1800:-1800; tone[i*2]=tone[i*2+1]=s; }
            if(api->audio_write(tone,n)!=(int)n) failed=1;
        }
        if(!failed && api->audio_drain && api->audio_drain()!=0) failed=1;
        api->audio_stop();
        api->print(failed?"Audio playback failed.\n":"Audio test completed.\n");
        return;
    }
    play = starts_with(args, "PLAY ");
    if (play) path = args + 5;
    else if (starts_with(args, "INFO ")) path = args + 5;
    else {
        api->print("Usage: AUDIO PLAY|INFO <file.mp3|file.aac> or AUDIO DRIVERS\n");
        return;
    }
    if (!ends_with(path, ".AAC")) {
        handle = api->lib_open("/SDOS/LIBS/MEDIA/AUDIO/MP3.LIB");
        if (handle >= 0) {
            probe = (mp3_file_probe_fn)api->lib_get_export(
                handle, "mp3_file_probe");
            create = (mp3_file_decoder_create_fn)api->lib_get_export(
                handle, "mp3_file_decoder_create");
            decode = (mp3_decoder_decode_fn)api->lib_get_export(
                handle, "mp3_decoder_decode");
            destroy = (mp3_decoder_destroy_fn)api->lib_get_export(
                handle, "mp3_decoder_destroy");
            if (probe && create && decode && destroy &&
                probe(api, path, &info)) codec = 1;
        }
    }
    if (codec == 0) {
        if (handle >= 0) api->lib_close(handle);
        handle = api->lib_open("/SDOS/LIBS/MEDIA/AUDIO/AAC.LIB");
        if (handle < 0) {
            api->print("Neither MP3.LIB nor AAC.LIB could decode this file.\n");
            return;
        }
        aac_probe = (aac_file_probe_fn)api->lib_get_export(
            handle, "aac_file_probe");
        aac_create = (aac_file_decoder_create_fn)api->lib_get_export(
            handle, "aac_file_decoder_create");
        aac_decode = (aac_decoder_decode_fn)api->lib_get_export(
            handle, "aac_decoder_decode");
        aac_destroy = (aac_decoder_destroy_fn)api->lib_get_export(
            handle, "aac_decoder_destroy");
        if (!aac_probe || !aac_create || !aac_decode || !aac_destroy ||
            !aac_probe(api, path, &aac_info)) {
            api->lib_close(handle);
            api->print("Unsupported or damaged MP3/AAC-LC stream.\n");
            return;
        }
        codec = 2;
    }
    api->print(codec == 1 ? "MP3: " : "AAC-LC: ");
    print_u32(api, codec == 1 ? info.sample_rate : aac_info.sample_rate);
    api->print(" Hz, ");
    print_u32(api, codec == 1 ? info.channels : aac_info.channels);
    api->print(" channel(s), ");
    if (codec == 1) {
        print_u32(api, info.bitrate_kbps);
        api->print(" kbps, ");
    }
    print_u32(api, codec == 1 ? info.duration_ms : aac_info.duration_ms);
    api->print(" ms\n");
    if (!play) {
        api->lib_close(handle);
        return;
    }
    int open_error=(!api->audio_open || !api->audio_write)?-1:
        api->audio_open(codec == 1 ? info.sample_rate : aac_info.sample_rate,
                       codec == 1 ? info.channels : aac_info.channels,16U);
    if (open_error != 0) {
        show_open_error(api,open_error);
        api->lib_close(handle);
        return;
    }
    if (codec == 1) {
        decoder = create(api, path);
        decode_function = (void*)decode;
        destroy_function = (void*)destroy;
    } else {
        decoder = aac_create(api, path);
        decode_function = (void*)aac_decode;
        destroy_function = (void*)aac_destroy;
    }
    if (!decoder) {
        api->audio_stop();
        api->lib_close(handle);
        api->print("Audio decoder allocation failed.\n");
        return;
    }
    {
        int result = play_buffered(api, codec, decode_function, decoder);
        if (result < 0) {
            api->print(result == -1 ? "Audio decode failed.\n" :
                                      "Audio device write failed.\n");
        }
    }
    api->audio_stop();
    if (codec == 1) ((mp3_decoder_destroy_fn)destroy_function)(decoder);
    else ((aac_decoder_destroy_fn)destroy_function)(decoder);
    api->lib_close(handle);
    api->print("Playback finished.\n");
}
