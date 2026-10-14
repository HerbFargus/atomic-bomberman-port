// bmport -- sound: the game's DirectSound, mixed in software and played through SDL2 audio.
//
// BM95's sound.c uses DirectSound the classic way: a secondary buffer per sound (DuplicateSoundBuffer for
// more of the same at once), filled with Lock/Unlock and played with Play/Stop, with SetVolume/SetPan/
// SetFrequency; music and long voices stream through looping buffers it refills as GetCurrentPosition
// moves on. The primary buffer only gets SetFormat/GetFormat. The sounds themselves are raw 22050 Hz
// 16-bit stereo PCM (the .RSS files).
//
// Here DirectSoundCreate hands out objects that keep each buffer in memory, and an SDL audio callback
// mixes every playing one at the device's rate: each at its own format and frequency (linear
// interpolation), volume in hundredths of a dB (-10000 = silence) and pan (the far side attenuated by the
// same rule), looping or not. The play cursor is what the mixer has consumed; the write cursor is a little
// ahead of it, as DirectSound reports. Like DirectSound, buffers without DSBCAPS_GLOBALFOCUS are silent
// while the game's window isn't in front (the game itself keeps running, see display.cpp).
// Without SDL2.dll or an audio device, DirectSoundCreate fails and the game runs silent, as it would have.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include <dsound.h>
#include <math.h>
#include <string.h>
#include <vector>
#include "SDL.h"

static SDL_AudioDeviceID g_dev;
static int g_rate = 48000;

struct Data {                                   // a buffer's memory, shared by its duplicates
    std::vector<uint8_t> bytes;
    WAVEFORMATEX fmt;
    int refs = 1;
};

struct Buffer : IDirectSoundBuffer {
    LONG refs = 1;
    Data* data = 0;                             // 0: the primary buffer
    DWORD flags = 0;
    WAVEFORMATEX primary_fmt = {};
    // mixing state (guarded by the audio device lock)
    bool playing = false, looping = false;
    double pos = 0;                             // in frames
    DWORD freq = 0;
    LONG volume = 0, pan = 0;
    float gain_l = 1, gain_r = 1;

    int frame_bytes() const { return data ? data->fmt.nBlockAlign : 4; }
    DWORD size() const { return data ? (DWORD)data->bytes.size() : 0; }
    void regain() {
        double v = volume <= -10000 ? 0 : pow(10.0, volume / 2000.0);
        double l = pan > 0 ? (pan >= 10000 ? 0 : pow(10.0, -pan / 2000.0)) : 1;
        double r = pan < 0 ? (pan <= -10000 ? 0 : pow(10.0, pan / 2000.0)) : 1;
        gain_l = (float)(v * l); gain_r = (float)(v * r);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override;
    HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS c) override {
        c->dwFlags = flags;
        c->dwBufferBytes = size();
        c->dwUnlockTransferRate = 0; c->dwPlayCpuOverhead = 0;
        return DS_OK;
    }
    // a session records what the game reads here (it waits on voices and music), and a replay hands
    // that back instead of the mixer's
    HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD play, LPDWORD write) override {
        DWORD pw[2] = {0, 0};
        if (!session_replaying()) position(&pw[0], &pw[1]);
        session_io(SK_DS_POS, pw, sizeof pw);
        if (play) *play = pw[0];
        if (write) *write = pw[1];
        return DS_OK;
    }
    void position(LPDWORD play, LPDWORD write) {
        if (!data) { *play = 0; *write = 0; return; }
        SDL_LockAudioDevice(g_dev);
        DWORD fb = frame_bytes(), frames = size() / fb;
        DWORD p = frames ? (DWORD)pos % frames : 0;
        // write: ~15 ms ahead of play while playing, as DirectSound keeps a little in flight
        DWORD ahead = playing ? (DWORD)(freq * 15 / 1000) : 0;
        SDL_UnlockAudioDevice(g_dev);
        *play = p * fb;
        *write = frames ? ((p + ahead) % frames) * fb : 0;
    }
    HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX f, DWORD n, LPDWORD written) override {
        const WAVEFORMATEX& src = data ? data->fmt : primary_fmt;
        DWORD c = n < sizeof src ? n : sizeof src;
        if (f) memcpy(f, &src, c);
        if (written) *written = sizeof src;
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVolume(LPLONG v) override { *v = volume; return DS_OK; }
    HRESULT STDMETHODCALLTYPE GetPan(LPLONG p) override { *p = pan; return DS_OK; }
    HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD f) override { *f = freq; return DS_OK; }
    HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD s) override {
        if (!session_replaying()) {
            SDL_LockAudioDevice(g_dev);
            *s = (playing ? DSBSTATUS_PLAYING : 0) | (playing && looping ? DSBSTATUS_LOOPING : 0);
            SDL_UnlockAudioDevice(g_dev);
        }
        session_io(SK_DS_STATUS, s, sizeof *s);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND, LPCDSBUFFERDESC) override { return DSERR_ALREADYINITIALIZED; }
    HRESULT STDMETHODCALLTYPE Lock(DWORD off, DWORD n, LPVOID* p1, LPDWORD n1, LPVOID* p2, LPDWORD n2, DWORD lf) override {
        if (!data) return DSERR_INVALIDCALL;
        DWORD sz = size();
        if (lf & DSBLOCK_ENTIREBUFFER) { off = 0; n = sz; }
        else if (lf & DSBLOCK_FROMWRITECURSOR) { DWORD p, w; position(&p, &w); off = w; }   // (not the game's read)
        if (off == sz) off = 0;
        if (off > sz || n > sz) return DSERR_INVALIDPARAM;
        uint8_t* b = data->bytes.data();
        if (off + n <= sz) {
            *p1 = b + off; *n1 = n;
            if (p2) *p2 = 0;
            if (n2) *n2 = 0;
        } else {
            *p1 = b + off; *n1 = sz - off;
            if (p2) *p2 = b;
            if (n2) *n2 = n - (sz - off);
        }
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE Play(DWORD, DWORD, DWORD f) override {
        if (!data) return DS_OK;                    // the primary buffer: always running
        SDL_LockAudioDevice(g_dev);
        playing = true;
        looping = (f & DSBPLAY_LOOPING) != 0;
        SDL_UnlockAudioDevice(g_dev);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD p) override {
        if (!data) return DS_OK;
        SDL_LockAudioDevice(g_dev);
        pos = (double)(p / frame_bytes());
        SDL_UnlockAudioDevice(g_dev);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX f) override {
        if (data) return DSERR_INVALIDCALL;
        primary_fmt = *f;
        primary_fmt.cbSize = 0;
        logf("audio: the game sets the primary format to %lu Hz, %u-bit, %u channel(s); mixing at %d Hz",
             f->nSamplesPerSec, f->wBitsPerSample, f->nChannels, g_rate);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVolume(LONG v) override {
        SDL_LockAudioDevice(g_dev);
        volume = v < -10000 ? -10000 : v > 0 ? 0 : v; regain();
        SDL_UnlockAudioDevice(g_dev);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPan(LONG p) override {
        SDL_LockAudioDevice(g_dev);
        pan = p < -10000 ? -10000 : p > 10000 ? 10000 : p; regain();
        SDL_UnlockAudioDevice(g_dev);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFrequency(DWORD f) override {
        SDL_LockAudioDevice(g_dev);
        freq = f == DSBFREQUENCY_ORIGINAL || !data ? (data ? data->fmt.nSamplesPerSec : 0) : f;
        SDL_UnlockAudioDevice(g_dev);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        SDL_LockAudioDevice(g_dev);
        playing = false;
        SDL_UnlockAudioDevice(g_dev);
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE Unlock(LPVOID, DWORD, LPVOID, DWORD) override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE Restore() override { return DS_OK; }   // never lost
};

static std::vector<Buffer*> g_buffers;           // every secondary buffer (guarded by the device lock)

ULONG STDMETHODCALLTYPE Buffer::Release() {
    LONG n = InterlockedDecrement(&refs);
    if (n > 0) return n;
    SDL_LockAudioDevice(g_dev);
    for (size_t i = 0; i < g_buffers.size(); i++)
        if (g_buffers[i] == this) { g_buffers.erase(g_buffers.begin() + i); break; }
    SDL_UnlockAudioDevice(g_dev);
    if (data && --data->refs == 0) delete data;
    delete this;
    return 0;
}

// one sample of channel ch (0 left, 1 right) at frame i, as -1..1
static inline float sample(const Data* d, DWORD i, int ch) {
    const WAVEFORMATEX& f = d->fmt;
    const uint8_t* p = d->bytes.data() + (size_t)i * f.nBlockAlign;
    int c = f.nChannels > 1 ? ch : 0;
    if (f.wBitsPerSample == 16) return ((const int16_t*)p)[c] * (1.0f / 32768);
    return (p[c] - 128) * (1.0f / 128);
}

static void SDLCALL mix(void*, Uint8* stream, int len) {
    float* out = (float*)stream;
    int frames = len / (int)(2 * sizeof(float));
    memset(stream, 0, len);
    bool in_front = display_in_front();
    for (Buffer* b : g_buffers) {
        if (!b->playing || !b->data) continue;
        const Data* d = b->data;
        DWORD total = (DWORD)(d->bytes.size() / (d->fmt.nBlockAlign ? d->fmt.nBlockAlign : 1));
        if (!total) { b->playing = false; continue; }
        bool audible = in_front || (b->flags & DSBCAPS_GLOBALFOCUS);
        double step = (double)(b->freq ? b->freq : d->fmt.nSamplesPerSec) / g_rate;
        double pos = b->pos;
        for (int i = 0; i < frames; i++) {
            if (pos >= total) {
                if (!b->looping) { b->playing = false; pos = 0; break; }
                pos = fmod(pos, (double)total);
            }
            if (audible) {
                DWORD i0 = (DWORD)pos, i1 = i0 + 1 < total ? i0 + 1 : (b->looping ? 0 : i0);
                float t = (float)(pos - i0);
                float l = sample(d, i0, 0) * (1 - t) + sample(d, i1, 0) * t;
                float r = sample(d, i0, 1) * (1 - t) + sample(d, i1, 1) * t;
                out[2 * i] += l * b->gain_l;
                out[2 * i + 1] += r * b->gain_r;
            }
            pos += step;
        }
        b->pos = pos;
    }
    for (int i = 0; i < 2 * frames; i++) out[i] = out[i] > 1 ? 1 : out[i] < -1 ? -1 : out[i];
}

struct DirectSound : IDirectSound {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC d, LPDIRECTSOUNDBUFFER* out, LPUNKNOWN) override {
        Buffer* b = new Buffer;
        b->flags = d->dwFlags;
        if (d->dwFlags & DSBCAPS_PRIMARYBUFFER) {
            b->primary_fmt.wFormatTag = WAVE_FORMAT_PCM; b->primary_fmt.nChannels = 2;
            b->primary_fmt.nSamplesPerSec = 22050; b->primary_fmt.wBitsPerSample = 8;
            b->primary_fmt.nBlockAlign = 2; b->primary_fmt.nAvgBytesPerSec = 44100;
            *out = b;
            return DS_OK;
        }
        if (!d->lpwfxFormat || d->dwBufferBytes == 0 || d->lpwfxFormat->wFormatTag != WAVE_FORMAT_PCM ||
            (d->lpwfxFormat->wBitsPerSample != 8 && d->lpwfxFormat->wBitsPerSample != 16) ||
            d->lpwfxFormat->nChannels < 1 || d->lpwfxFormat->nChannels > 2) {
            static bool told;
            if (!told) { told = true; logf("audio: a sound buffer in a format the mixer doesn't take: refused"); }
            delete b;
            return DSERR_BADFORMAT;
        }
        b->data = new Data;
        b->data->fmt = *d->lpwfxFormat;
        b->data->fmt.cbSize = 0;
        b->data->fmt.nBlockAlign = (WORD)(b->data->fmt.nChannels * b->data->fmt.wBitsPerSample / 8);
        b->data->bytes.assign(d->dwBufferBytes, b->data->fmt.wBitsPerSample == 8 ? 0x80 : 0);
        b->freq = b->data->fmt.nSamplesPerSec;
        static int n;
        if (n++ < 3) logf("audio: sound buffer %lu bytes, %lu Hz %u-bit %u ch, flags %08lx", d->dwBufferBytes,
                          b->data->fmt.nSamplesPerSec, b->data->fmt.wBitsPerSample, b->data->fmt.nChannels, d->dwFlags);
        SDL_LockAudioDevice(g_dev);
        g_buffers.push_back(b);
        SDL_UnlockAudioDevice(g_dev);
        *out = b;
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS c) override {
        DWORD size = c->dwSize ? c->dwSize : sizeof *c;
        memset(c, 0, size);
        c->dwSize = size;
        c->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT |
                     DSCAPS_CONTINUOUSRATE | DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO |
                     DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT;
        c->dwMinSecondarySampleRate = 100; c->dwMaxSecondarySampleRate = 200000;
        c->dwMaxHwMixingAllBuffers = c->dwMaxHwMixingStaticBuffers = c->dwMaxHwMixingStreamingBuffers = 0;
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER src, LPDIRECTSOUNDBUFFER* out) override {
        Buffer* s = (Buffer*)src;
        if (!s || !s->data) return DSERR_INVALIDPARAM;
        Buffer* b = new Buffer;
        b->flags = s->flags;
        b->data = s->data;
        b->data->refs++;
        b->freq = s->data->fmt.nSamplesPerSec;
        SDL_LockAudioDevice(g_dev);
        g_buffers.push_back(b);
        SDL_UnlockAudioDevice(g_dev);
        *out = b;
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE Compact() override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD c) override { *c = DSSPEAKER_STEREO; return DS_OK; }
    HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD) override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(LPCGUID) override { return DSERR_ALREADYINITIALIZED; }
};
static DirectSound g_dsound;

static HRESULT WINAPI my_DirectSoundCreate(LPCGUID, LPDIRECTSOUND* out, LPUNKNOWN) {
    *out = 0;
    if (!g_dev) {
        if (!sdl_available() || SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            logf("audio: no SDL audio (%s): the game runs silent", sdl_available() ? SDL_GetError() : "no SDL2.dll");
            return DSERR_NODRIVER;
        }
        SDL_AudioSpec want = {}, got = {};
        want.freq = 48000; want.format = AUDIO_F32SYS; want.channels = 2; want.samples = 512;
        want.callback = mix;
        g_dev = SDL_OpenAudioDevice(0, 0, &want, &got, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        if (!g_dev) {
            logf("audio: couldn't open an audio device (%s): the game runs silent", SDL_GetError());
            return DSERR_NODRIVER;
        }
        g_rate = got.freq;
        SDL_PauseAudioDevice(g_dev, 0);
        logf("audio: DirectSound -> SDL audio on '%s', %d Hz, %d-frame chunks", SDL_GetCurrentAudioDriver(),
             got.freq, got.samples);
    }
    *out = &g_dsound;
    return DS_OK;
}

void audio_init() {
    if (iat_patch("dsound.dll", "DirectSoundCreate", (void*)my_DirectSoundCreate))
        logf("audio: DirectSoundCreate redirected");
    else
        logf("audio: couldn't redirect DirectSoundCreate");
}
