#include "playback.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#define MINIMP4_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "minimp4.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace playback {
namespace {

bool              g_ok = false;
SDL_AudioDeviceID g_dev = 0;
SDL_AudioSpec     g_devSpec{};
SDL_AudioStream*  g_stream = nullptr;

Uint8*        g_pcm = nullptr;    // SDL_malloc'd interleaved samples
Uint32        g_pcmLen = 0;       // bytes
Uint32        g_cursor = 0;       // bytes already fed to the stream
SDL_AudioSpec g_spec{};           // format of g_pcm
int           g_bytesPerSec = 0;
bool          g_paused = false;
float         g_volume = 0.8f;

bool hasSuffix(const char* s, const char* suf) {
    size_t ls = std::strlen(s), lx = std::strlen(suf);
    if (ls < lx) return false;
    for (size_t i = 0; i < lx; ++i) {
        char a = s[ls - lx + i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (a != suf[i]) return false;
    }
    return true;
}

// --------------------------------------------------------------------- m4a
// AAC inside an MP4 container. minimp4 (vendored) demuxes; the raw AAC
// frames go to the system libfaad2 decoder, which is loaded with dlopen so
// there is no build-time dependency — without it .m4a files just fail to
// load and everything else keeps working.

// Mirror of the (stable) NeAACDec ABI from faad2's neaacdec.h, so no dev
// headers are needed. Output format is left at the default FAAD_FMT_16BIT.
struct FaadFrameInfo {
    unsigned long bytesconsumed;
    unsigned long samples;        // total across channels
    unsigned char channels;
    unsigned char error;
    unsigned long samplerate;
    unsigned char sbr;
    unsigned char object_type;
    unsigned char header_type;
    unsigned char num_front_channels;
    unsigned char num_side_channels;
    unsigned char num_back_channels;
    unsigned char num_lfe_channels;
    unsigned char channel_position[64];
    unsigned char ps;
};

struct FaadApi {
    void* (*Open)();
    char  (*Init2)(void*, unsigned char* dsi, unsigned long dsiBytes,
                   unsigned long* sampleRate, unsigned char* channels);
    void* (*Decode)(void*, FaadFrameInfo*, unsigned char*, unsigned long);
    void  (*Close)(void*);
    bool ok;
};

const FaadApi& faad() {
    static FaadApi api = [] {
        FaadApi a{};
#ifndef _WIN32
        void* so = dlopen("libfaad.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!so) so = dlopen("libfaad.so", RTLD_NOW | RTLD_LOCAL);
        if (!so) so = dlopen("libfaad.2.dylib", RTLD_NOW | RTLD_LOCAL);
        if (so) {
            a.Open   = (decltype(a.Open))dlsym(so, "NeAACDecOpen");
            a.Init2  = (decltype(a.Init2))dlsym(so, "NeAACDecInit2");
            a.Decode = (decltype(a.Decode))dlsym(so, "NeAACDecDecode");
            a.Close  = (decltype(a.Close))dlsym(so, "NeAACDecClose");
            a.ok = a.Open && a.Init2 && a.Decode && a.Close;
        }
#endif
        return a;
    }();
    return api;
}

int mp4ReadCb(int64_t offset, void* buffer, size_t size, void* token) {
    const std::vector<uint8_t>* file = (const std::vector<uint8_t>*)token;
    if (offset < 0 || (uint64_t)offset + size > file->size()) return 1;
    std::memcpy(buffer, file->data() + offset, size);
    return 0;
}

bool decodeM4a(const std::string& path) {
    const FaadApi& fa = faad();
    if (!fa.ok) {
        std::fprintf(stderr, "playback: %s: libfaad2 not available\n",
                     path.c_str());
        return false;
    }

    std::vector<uint8_t> file;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fseek(f, 0, SEEK_END);
        long n = std::ftell(f);
        std::rewind(f);
        if (n > 0) {
            file.resize((size_t)n);
            if (std::fread(file.data(), 1, file.size(), f) != file.size())
                file.clear();
        }
        std::fclose(f);
    }
    if (file.empty()) return false;

    MP4D_demux_t mp4{};
    if (!MP4D_open(&mp4, mp4ReadCb, &file, (int64_t)file.size())) {
        std::fprintf(stderr, "playback: %s: not a valid MP4\n", path.c_str());
        return false;
    }

    int nt = -1;  // first AAC audio track (ALAC etc. won't match)
    for (unsigned t = 0; t < mp4.track_count; ++t) {
        unsigned oti = mp4.track[t].object_type_indication;
        if (mp4.track[t].handler_type == MP4D_HANDLER_TYPE_SOUN &&
            (oti == MP4_OBJECT_TYPE_AUDIO_ISO_IEC_14496_3 ||
             (oti >= MP4_OBJECT_TYPE_AUDIO_ISO_IEC_13818_7_MAIN_PROFILE &&
              oti <= MP4_OBJECT_TYPE_AUDIO_ISO_IEC_13818_7_SSR_PROFILE))) {
            nt = (int)t;
            break;
        }
    }
    if (nt < 0) {
        std::fprintf(stderr, "playback: %s: no AAC track\n", path.c_str());
        MP4D_close(&mp4);
        return false;
    }
    MP4D_track_t* tr = mp4.track + nt;

    void* h = fa.Open();
    unsigned long initRate = 0;
    unsigned char initCh = 0;
    if (!h || fa.Init2(h, tr->dsi, tr->dsi_bytes, &initRate, &initCh) < 0) {
        if (h) fa.Close(h);
        MP4D_close(&mp4);
        return false;
    }

    // Decoded frame info is authoritative for rate/channels: HE-AAC (SBR)
    // doubles the sample rate relative to what the container declares.
    std::vector<uint8_t> pcm;
    unsigned rate = 0, chans = 0;
    for (unsigned i = 0; i < tr->sample_count; ++i) {
        unsigned frameBytes = 0, ts = 0, dur = 0;
        MP4D_file_offset_t ofs =
            MP4D_frame_offset(&mp4, (unsigned)nt, i, &frameBytes, &ts, &dur);
        if (!frameBytes || ofs + frameBytes > file.size()) break;
        FaadFrameInfo fi{};
        void* out = fa.Decode(h, &fi, file.data() + ofs, frameBytes);
        if (fi.error || !out || !fi.samples) continue;
        if (!rate) { rate = (unsigned)fi.samplerate; chans = fi.channels; }
        const uint8_t* s = (const uint8_t*)out;
        pcm.insert(pcm.end(), s, s + fi.samples * sizeof(int16_t));
    }
    fa.Close(h);
    MP4D_close(&mp4);

    if (pcm.empty() || !rate || !chans) return false;
    g_spec.format   = SDL_AUDIO_S16;
    g_spec.channels = (int)chans;
    g_spec.freq     = (int)rate;
    g_pcmLen = (Uint32)pcm.size();
    g_pcm = (Uint8*)SDL_malloc(g_pcmLen);
    if (g_pcm) std::memcpy(g_pcm, pcm.data(), g_pcmLen);
    return g_pcm != nullptr;
}

bool decodeFile(const std::string& path) {
    if (hasSuffix(path.c_str(), ".m4a")) return decodeM4a(path);
    if (hasSuffix(path.c_str(), ".mp3")) {
        drmp3_config cfg{};
        drmp3_uint64 frames = 0;
        float* pcm = drmp3_open_file_and_read_pcm_frames_f32(
            path.c_str(), &cfg, &frames, nullptr);
        if (!pcm) return false;
        g_spec.format   = SDL_AUDIO_F32;
        g_spec.channels = (int)cfg.channels;
        g_spec.freq     = (int)cfg.sampleRate;
        g_pcmLen = (Uint32)(frames * cfg.channels * sizeof(float));
        g_pcm = (Uint8*)SDL_malloc(g_pcmLen);
        if (g_pcm) std::memcpy(g_pcm, pcm, g_pcmLen);
        drmp3_free(pcm, nullptr);
        return g_pcm != nullptr;
    }
    if (!SDL_LoadWAV(path.c_str(), &g_spec, &g_pcm, &g_pcmLen)) {
        std::fprintf(stderr, "playback: %s: %s\n", path.c_str(), SDL_GetError());
        return false;
    }
    return true;
}

// Feed up to ~1 second ahead of the device.
void topUp() {
    if (!g_stream || g_paused || g_cursor >= g_pcmLen) return;
    const Uint32 ahead = (Uint32)g_bytesPerSec;
    while (g_cursor < g_pcmLen &&
           SDL_GetAudioStreamQueued(g_stream) < (int)ahead) {
        Uint32 chunk = std::min<Uint32>(g_bytesPerSec / 4, g_pcmLen - g_cursor);
        if (!SDL_PutAudioStreamData(g_stream, g_pcm + g_cursor, (int)chunk))
            break;
        g_cursor += chunk;
    }
    if (g_cursor >= g_pcmLen) SDL_FlushAudioStream(g_stream);
}

void freeTrack() {
    if (g_stream) {
        SDL_UnbindAudioStream(g_stream);
        SDL_DestroyAudioStream(g_stream);
        g_stream = nullptr;
    }
    if (g_pcm) SDL_free(g_pcm);
    g_pcm = nullptr;
    g_pcmLen = g_cursor = 0;
}

}  // namespace

bool init() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "playback: SDL_INIT_AUDIO failed: %s\n",
                     SDL_GetError());
        return false;
    }
    g_dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (!g_dev) {
        std::fprintf(stderr, "playback: no audio device: %s\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    SDL_GetAudioDeviceFormat(g_dev, &g_devSpec, nullptr);
    g_ok = true;
    return true;
}

bool ready() { return g_ok; }

void shutdown() {
    freeTrack();
    if (g_dev) SDL_CloseAudioDevice(g_dev);
    g_dev = 0;
    if (g_ok) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    g_ok = false;
}

bool play(const std::string& path) {
    freeTrack();
    if (!decodeFile(path)) return false;
    g_bytesPerSec = g_spec.freq * g_spec.channels *
                    (SDL_AUDIO_BITSIZE(g_spec.format) / 8);
    g_paused = false;
    if (!g_ok) return true;  // decoded fine; silent without a device

    g_stream = SDL_CreateAudioStream(&g_spec, &g_devSpec);
    if (!g_stream) return true;
    SDL_SetAudioStreamGain(g_stream, g_volume);
    if (!SDL_BindAudioStream(g_dev, g_stream)) {
        SDL_DestroyAudioStream(g_stream);
        g_stream = nullptr;
        return true;
    }
    // Pausing pauses the *device*; a stream destroyed while paused would
    // otherwise leave the device silent for every track loaded after it.
    SDL_ResumeAudioStreamDevice(g_stream);
    topUp();
    return true;
}

void stop() { freeTrack(); }

void setPaused(bool p) {
    if (g_paused == p) return;
    g_paused = p;
    if (!g_stream) return;
    if (p) SDL_PauseAudioStreamDevice(g_stream);
    else   SDL_ResumeAudioStreamDevice(g_stream);
}

bool paused() { return g_paused; }
bool active() { return g_pcm != nullptr; }

bool finished() {
    if (!g_pcm) return false;
    if (!g_stream) return true;  // no device: pretend it ended instantly
    return g_cursor >= g_pcmLen &&
           SDL_GetAudioStreamQueued(g_stream) == 0 &&
           SDL_GetAudioStreamAvailable(g_stream) == 0;
}

double duration() {
    return g_bytesPerSec > 0 ? (double)g_pcmLen / g_bytesPerSec : 0.0;
}

double position() {
    if (!g_pcm || g_bytesPerSec <= 0) return 0.0;
    Uint32 queued = g_stream ? (Uint32)SDL_GetAudioStreamQueued(g_stream) : 0;
    Uint32 played = g_cursor > queued ? g_cursor - queued : 0;
    return (double)played / g_bytesPerSec;
}

void seekTo(double secs) {
    if (!g_pcm || g_bytesPerSec <= 0) return;
    secs = std::clamp(secs, 0.0, duration());
    Uint32 frameBytes = (Uint32)(g_spec.channels *
                                 (SDL_AUDIO_BITSIZE(g_spec.format) / 8));
    Uint32 off = (Uint32)(secs * g_bytesPerSec);
    off -= off % frameBytes;  // stay frame-aligned
    g_cursor = std::min(off, g_pcmLen);
    if (g_stream) {
        SDL_ClearAudioStream(g_stream);
        topUp();
    }
}

int channels()   { return g_pcm ? g_spec.channels : 0; }
int sampleRate() { return g_pcm ? g_spec.freq : 0; }

int visSamples(float* out, int n) {
    if (!g_pcm || g_bytesPerSec <= 0) return 0;
    const int bps = SDL_AUDIO_BITSIZE(g_spec.format) / 8;
    const int ch = g_spec.channels;
    if (bps <= 0 || ch <= 0) return 0;
    Uint32 queued = g_stream ? (Uint32)SDL_GetAudioStreamQueued(g_stream) : 0;
    Uint32 played = g_cursor > queued ? g_cursor - queued : 0;
    Uint32 frame = played / (Uint32)(bps * ch);
    Uint32 total = g_pcmLen / (Uint32)(bps * ch);
    int got = 0;
    for (; got < n && frame < total; ++got, ++frame) {
        const Uint8* p = g_pcm + (size_t)frame * bps * ch;
        float acc = 0;
        for (int c = 0; c < ch; ++c) {
            if (g_spec.format == SDL_AUDIO_F32)
                acc += ((const float*)p)[c];
            else if (g_spec.format == SDL_AUDIO_S16)
                acc += ((const Sint16*)p)[c] / 32768.0f;
            else if (g_spec.format == SDL_AUDIO_U8)
                acc += (((const Uint8*)p)[c] - 128) / 128.0f;
            else
                return 0;
        }
        out[got] = acc / ch;
    }
    return got;
}

void setVolume(float v) {
    g_volume = std::clamp(v, 0.0f, 1.0f);
    if (g_stream) SDL_SetAudioStreamGain(g_stream, g_volume);
}

float volume() { return g_volume; }

void update() { topUp(); }

}  // namespace playback
