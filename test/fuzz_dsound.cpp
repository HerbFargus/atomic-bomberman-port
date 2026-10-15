// fuzz_dsound -- a made-up DirectSound for the sound library's fuzz (stage 2.4a).
//
// The library (sound.c) talks to DirectSound through COM: an IDirectSound from DirectSoundCreate, and
// IDirectSoundBuffers it creates, locks, fills, plays, positions and releases. Both sides of a fuzz case run
// against this fake, so it has to behave the same way every time from the same start: everything it holds is in
// one block (g_ds), which a case registers as a compared region -- the fuzz puts it back between the sides and
// compares it after, the log of every call included.
//
//   - each call is logged by value: the method, which object (an index), its numbers; a pointer into one of the
//     fake's own buffers is logged as an offset, a caller's out-pointer not at all (its address is the caller's)
//   - play and write cursors move on by a step each time they're read (the step per buffer, from the case)
//   - any call can fail with an error code, from a schedule the case sets (a generator in g_ds, so both sides
//     see the same failures)
//   - the multimedia timer (timeSetEvent/timeKillEvent) is logged and never fires
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <string.h>
#include "fuzz.h"

namespace {

enum : uint32_t { k_max_buffers = 16, k_data = 512 * 1024, k_log = 256 };
const uint32_t DS_OK = 0, E_NOINTERFACE_ = 0x80004002, DSERR_GENERIC = 0x80004005, DSERR_OUTOFMEMORY = 0x8007000e,
               DSERR_BUFFERLOST = 0x88780096, DSERR_INVALIDCALL = 0x88780032, DSERR_INVALIDPARAM = 0x80070057;

struct FakeBuffer {
    uint32_t vtbl;              // -> the buffer vtable (an object's first dword)
    uint32_t used, refs, primary;
    uint32_t flags, bytes;      // from the DSBUFFERDESC
    uint8_t format[20];         // its WAVEFORMATEX (18 bytes)
    uint32_t data;              // offset into g_ds.data
    uint32_t play, write, step; // cursors, and how far they move per read
    uint32_t status;            // DSBSTATUS_PLAYING 1, _LOOPING 4, _BUFFERLOST 2
    int32_t volume, pan;
    uint32_t frequency;
    uint32_t locks;             // Lock calls not yet unlocked
};
struct LogEntry { uint32_t method, obj, a[6]; };
struct FakeDs {
    uint32_t vtbl;              // the IDirectSound object: g_ds itself
    uint32_t refs, created, coop_level, speaker;
    uint32_t fail_seed, fail_rate;   // a generator: each call fails when it says (rate in 1/256ths)
    uint32_t step_seed;
    uint32_t timer_next, timers_live;
    FakeBuffer buffers[k_max_buffers];
    uint32_t data_used;
    uint32_t log_count;
    LogEntry log[k_log];
    uint8_t data[k_data];
};
FakeDs g_ds;
uint32_t g_ds_vtbl[11], g_dsb_vtbl[21];

void note(uint32_t method, uint32_t obj, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0, uint32_t a4 = 0,
          uint32_t a5 = 0) {
    if (g_ds.log_count >= k_log) return;
    LogEntry& e = g_ds.log[g_ds.log_count++];
    e.method = method; e.obj = obj;
    e.a[0] = a0; e.a[1] = a1; e.a[2] = a2; e.a[3] = a3; e.a[4] = a4; e.a[5] = a5;
}
// the next failure decision (a xorshift in g_ds): the error to return, or DS_OK
uint32_t fail(uint32_t err) {
    if (!g_ds.fail_rate) return DS_OK;
    uint32_t x = g_ds.fail_seed;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_ds.fail_seed = x;
    return (x & 0xff) < g_ds.fail_rate ? err : DS_OK;
}
uint32_t buf_index(uint32_t self) {
    for (uint32_t i = 0; i < k_max_buffers; i++) if ((uint32_t)&g_ds.buffers[i] == self) return i + 1;
    return 0xff;                                   // (not one of ours)
}
FakeBuffer* buf(uint32_t self) { const uint32_t i = buf_index(self); return i <= k_max_buffers ? &g_ds.buffers[i - 1] : 0; }
uint32_t data_offset(uint32_t p) {                 // a pointer into the data, as an offset (else as it is, marked)
    const uint32_t b = (uint32_t)g_ds.data;
    return p >= b && p < b + k_data ? p - b : 0xdead0000 | (p & 0xffff);
}
FakeBuffer* new_buffer(uint32_t flags, uint32_t bytes, const uint8_t* fmt) {
    for (uint32_t i = 0; i < k_max_buffers; i++) {
        FakeBuffer& b = g_ds.buffers[i];
        if (b.used) continue;
        const bool primary = (flags & 1) != 0;
        if (!primary && (bytes == 0 || bytes > k_data - g_ds.data_used)) return 0;
        memset(&b, 0, sizeof b);
        b.vtbl = (uint32_t)g_dsb_vtbl;
        b.used = 1; b.refs = 1; b.primary = primary;
        b.flags = flags; b.bytes = primary ? 0x10000 : bytes;
        if (fmt) memcpy(b.format, fmt, 18);
        b.data = primary ? 0 : g_ds.data_used;
        if (!primary) g_ds.data_used += (bytes + 3) & ~3u;
        g_ds.step_seed = g_ds.step_seed * 1103515245u + 12345u;
        b.step = 1 + (g_ds.step_seed >> 16) % (b.bytes / 4 + 1);
        b.volume = 0; b.pan = 0; b.frequency = fmt ? *(const uint32_t*)(fmt + 4) : 22050;
        return &b;
    }
    return 0;
}

// ---- IDirectSound ----------------------------------------------------------------------------------------------
uint32_t __stdcall ds_QueryInterface(uint32_t self, uint32_t, uint32_t* out) { note(0x100, 0); if (out) *out = 0; return E_NOINTERFACE_; }
uint32_t __stdcall ds_AddRef(uint32_t) { note(0x101, 0); return ++g_ds.refs; }
uint32_t __stdcall ds_Release(uint32_t) { note(0x102, 0); return g_ds.refs ? --g_ds.refs : 0; }
// (desc: dwSize, dwFlags, dwBufferBytes, dwReserved, lpwfxFormat)
uint32_t __stdcall ds_CreateSoundBuffer(uint32_t self, const uint32_t* desc, uint32_t* out, uint32_t outer) {
    const uint8_t* fmt = desc ? (const uint8_t*)desc[4] : 0;
    note(0x103, 0, desc ? desc[0] : 0, desc ? desc[1] : 0, desc ? desc[2] : 0, fmt ? *(const uint32_t*)fmt : 0,
         fmt ? *(const uint32_t*)(fmt + 4) : 0, fmt ? *(const uint32_t*)(fmt + 12) : 0);
    if (!desc || !out) return DSERR_INVALIDPARAM;
    if (const uint32_t e = fail(DSERR_OUTOFMEMORY)) { *out = 0; return e; }
    FakeBuffer* b = new_buffer(desc[1], desc[2], fmt);
    if (!b) { *out = 0; return DSERR_OUTOFMEMORY; }
    g_ds.created++;
    *out = (uint32_t)b;
    return DS_OK;
}
uint32_t __stdcall ds_GetCaps(uint32_t, uint32_t* caps) {
    note(0x104, 0, caps ? caps[0] : 0);
    if (!caps) return DSERR_INVALIDPARAM;
    const uint32_t n = caps[0] >= 4 && caps[0] <= 0x60 ? caps[0] : 0x60;
    memset(caps + 1, 0, n - 4);
    caps[1] = 0x0f0f;                              // dwFlags: the usual PRIMARY/SECONDARY MONO/STEREO 8/16BIT
    return fail(DSERR_GENERIC);
}
uint32_t __stdcall ds_DuplicateSoundBuffer(uint32_t, uint32_t orig, uint32_t* out) {
    note(0x105, 0, buf_index(orig));
    FakeBuffer* o = buf(orig);
    if (!o || !out) return DSERR_INVALIDPARAM;
    FakeBuffer* b = new_buffer(o->flags, o->bytes, o->format);
    if (!b) { *out = 0; return DSERR_OUTOFMEMORY; }
    *out = (uint32_t)b;
    return DS_OK;
}
uint32_t __stdcall ds_SetCooperativeLevel(uint32_t, uint32_t hwnd, uint32_t level) {
    note(0x106, 0, hwnd != 0, level);
    g_ds.coop_level = level;
    return fail(DSERR_INVALIDPARAM);
}
uint32_t __stdcall ds_Compact(uint32_t) { note(0x107, 0); return DS_OK; }
uint32_t __stdcall ds_GetSpeakerConfig(uint32_t, uint32_t* cfg) { note(0x108, 0); if (cfg) *cfg = g_ds.speaker; return DS_OK; }
uint32_t __stdcall ds_SetSpeakerConfig(uint32_t, uint32_t cfg) { note(0x109, 0, cfg); g_ds.speaker = cfg; return DS_OK; }
uint32_t __stdcall ds_Initialize(uint32_t, uint32_t guid) { note(0x10a, 0, guid != 0); return DS_OK; }

// ---- IDirectSoundBuffer ----------------------------------------------------------------------------------------
uint32_t __stdcall dsb_QueryInterface(uint32_t self, uint32_t, uint32_t* out) { note(0x200, buf_index(self)); if (out) *out = 0; return E_NOINTERFACE_; }
uint32_t __stdcall dsb_AddRef(uint32_t self) { note(0x201, buf_index(self)); FakeBuffer* b = buf(self); return b ? ++b->refs : 0; }
uint32_t __stdcall dsb_Release(uint32_t self) {
    note(0x202, buf_index(self));
    FakeBuffer* b = buf(self);
    if (!b || !b->refs) return 0;
    if (--b->refs == 0) { b->used = 0; b->status = 0; }
    return b->refs;
}
uint32_t __stdcall dsb_GetCaps(uint32_t self, uint32_t* caps) {
    note(0x203, buf_index(self), caps ? caps[0] : 0);
    FakeBuffer* b = buf(self);
    if (!b || !caps) return DSERR_INVALIDPARAM;
    caps[1] = b->flags; caps[2] = b->bytes; caps[3] = 0; caps[4] = 0;
    return DS_OK;
}
uint32_t __stdcall dsb_GetCurrentPosition(uint32_t self, uint32_t* play, uint32_t* write) {
    note(0x204, buf_index(self), play != 0, write != 0);
    FakeBuffer* b = buf(self);
    if (!b) return DSERR_INVALIDPARAM;
    // (failing, it still writes 0s: the library reads the play cursor even then, and in the original that's its
    // uninitialised stack word -- an address that differs between the sides)
    if (const uint32_t e = fail(DSERR_BUFFERLOST)) { if (play) *play = 0; if (write) *write = 0; return e; }
    if (b->status & 1) {
        b->play = (b->play + b->step) % b->bytes;
        if (!(b->status & 4) && b->play < b->step) b->status &= ~1u;    // (a one-shot ran off its end)
    }
    b->write = (b->play + b->bytes / 8) % b->bytes;
    if (play) *play = b->play;
    if (write) *write = b->write;
    return DS_OK;
}
uint32_t __stdcall dsb_GetFormat(uint32_t self, uint8_t* fmt, uint32_t size, uint32_t* written) {
    note(0x205, buf_index(self), size);
    FakeBuffer* b = buf(self);
    if (!b) return DSERR_INVALIDPARAM;
    if (fmt) memcpy(fmt, b->format, size < 18 ? size : 18);
    if (written) *written = 18;
    return DS_OK;
}
uint32_t __stdcall dsb_GetVolume(uint32_t self, int32_t* v) { note(0x206, buf_index(self)); FakeBuffer* b = buf(self); if (!b) return DSERR_INVALIDPARAM; if (v) *v = b->volume; return fail(DSERR_GENERIC); }
uint32_t __stdcall dsb_GetPan(uint32_t self, int32_t* p) { note(0x207, buf_index(self)); FakeBuffer* b = buf(self); if (!b) return DSERR_INVALIDPARAM; if (p) *p = b->pan; return DS_OK; }
uint32_t __stdcall dsb_GetFrequency(uint32_t self, uint32_t* f) { note(0x208, buf_index(self)); FakeBuffer* b = buf(self); if (!b) return DSERR_INVALIDPARAM; if (f) *f = b->frequency; return DS_OK; }
uint32_t __stdcall dsb_GetStatus(uint32_t self, uint32_t* s) {
    note(0x209, buf_index(self));
    FakeBuffer* b = buf(self);
    if (!b) return DSERR_INVALIDPARAM;
    if (s) *s = b->status;
    return fail(DSERR_GENERIC);
}
uint32_t __stdcall dsb_Initialize(uint32_t self, uint32_t, uint32_t) { note(0x20a, buf_index(self)); return DSERR_INVALIDCALL; }
// Lock(offset, bytes, &p1, &n1, &p2, &n2, flags): flags 1 from the write cursor, 2 the whole buffer; the part past
// the end wraps to the start (p2/n2)
uint32_t __stdcall dsb_Lock(uint32_t self, uint32_t off, uint32_t bytes, uint32_t* p1, uint32_t* n1, uint32_t* p2,
                            uint32_t* n2, uint32_t flags) {
    note(0x20b, buf_index(self), off, bytes, flags, p2 != 0);
    FakeBuffer* b = buf(self);
    if (!b || b->primary || !p1 || !n1) return DSERR_INVALIDPARAM;
    if (const uint32_t e = fail(DSERR_BUFFERLOST)) return e;
    if (flags & 1) off = b->write;
    if (flags & 2) { off = 0; bytes = b->bytes; }
    if (off >= b->bytes || bytes > b->bytes) return DSERR_INVALIDPARAM;
    uint8_t* d = g_ds.data + b->data;
    const uint32_t first = bytes < b->bytes - off ? bytes : b->bytes - off;
    *p1 = (uint32_t)(d + off);
    *n1 = first;
    if (p2) *p2 = first < bytes ? (uint32_t)d : 0;
    if (n2) *n2 = bytes - first;
    b->locks++;
    return DS_OK;
}
uint32_t __stdcall dsb_Play(uint32_t self, uint32_t r1, uint32_t r2, uint32_t flags) {
    note(0x20c, buf_index(self), r1, r2, flags);
    FakeBuffer* b = buf(self);
    if (!b) return DSERR_INVALIDPARAM;
    if (const uint32_t e = fail(DSERR_BUFFERLOST)) return e;
    b->status = 1 | (flags & 1 ? 4 : 0);
    return DS_OK;
}
uint32_t __stdcall dsb_SetCurrentPosition(uint32_t self, uint32_t pos) {
    note(0x20d, buf_index(self), pos);
    FakeBuffer* b = buf(self);
    if (!b || b->primary) return DSERR_INVALIDCALL;
    b->play = pos % b->bytes;
    return DS_OK;
}
uint32_t __stdcall dsb_SetFormat(uint32_t self, const uint8_t* fmt) {
    note(0x20e, buf_index(self), fmt ? *(const uint32_t*)fmt : 0, fmt ? *(const uint32_t*)(fmt + 4) : 0, fmt ? *(const uint32_t*)(fmt + 12) : 0);
    FakeBuffer* b = buf(self);
    if (!b || !fmt) return DSERR_INVALIDPARAM;
    memcpy(b->format, fmt, 18);
    return fail(DSERR_GENERIC);
}
uint32_t __stdcall dsb_SetVolume(uint32_t self, int32_t v) {
    note(0x20f, buf_index(self), (uint32_t)v);
    FakeBuffer* b = buf(self);
    if (!b) return DSERR_INVALIDPARAM;
    if (v > 0 || v < -10000) return DSERR_INVALIDPARAM;
    b->volume = v;
    return DS_OK;
}
uint32_t __stdcall dsb_SetPan(uint32_t self, int32_t p) {
    note(0x210, buf_index(self), (uint32_t)p);
    FakeBuffer* b = buf(self);
    if (!b) return DSERR_INVALIDPARAM;
    if (p > 10000 || p < -10000) return DSERR_INVALIDPARAM;
    b->pan = p;
    return DS_OK;
}
uint32_t __stdcall dsb_SetFrequency(uint32_t self, uint32_t f) { note(0x211, buf_index(self), f); FakeBuffer* b = buf(self); if (!b) return DSERR_INVALIDPARAM; b->frequency = f; return DS_OK; }
uint32_t __stdcall dsb_Stop(uint32_t self) { note(0x212, buf_index(self)); FakeBuffer* b = buf(self); if (!b) return DSERR_INVALIDPARAM; b->status &= ~5u; return DS_OK; }
uint32_t __stdcall dsb_Unlock(uint32_t self, uint32_t p1, uint32_t n1, uint32_t p2, uint32_t n2) {
    note(0x213, buf_index(self), data_offset(p1), n1, p2 ? data_offset(p2) : 0, n2);
    FakeBuffer* b = buf(self);
    if (!b || !b->locks) return DSERR_INVALIDCALL;
    b->locks--;
    return DS_OK;
}
uint32_t __stdcall dsb_Restore(uint32_t self) { note(0x214, buf_index(self)); FakeBuffer* b = buf(self); if (!b) return DSERR_INVALIDPARAM; b->status &= ~2u; return DS_OK; }

void make_vtables() {
    static const void* const ds[] = {ds_QueryInterface, ds_AddRef, ds_Release, ds_CreateSoundBuffer, ds_GetCaps,
                                     ds_DuplicateSoundBuffer, ds_SetCooperativeLevel, ds_Compact, ds_GetSpeakerConfig,
                                     ds_SetSpeakerConfig, ds_Initialize};
    static const void* const dsb[] = {dsb_QueryInterface, dsb_AddRef, dsb_Release, dsb_GetCaps, dsb_GetCurrentPosition,
                                      dsb_GetFormat, dsb_GetVolume, dsb_GetPan, dsb_GetFrequency, dsb_GetStatus,
                                      dsb_Initialize, dsb_Lock, dsb_Play, dsb_SetCurrentPosition, dsb_SetFormat,
                                      dsb_SetVolume, dsb_SetPan, dsb_SetFrequency, dsb_Stop, dsb_Unlock, dsb_Restore};
    for (int i = 0; i < 11; i++) g_ds_vtbl[i] = (uint32_t)ds[i];
    for (int i = 0; i < 21; i++) g_dsb_vtbl[i] = (uint32_t)dsb[i];
}

}  // namespace

// ---- the imports -----------------------------------------------------------------------------------------------
uint32_t __stdcall fake_DirectSoundCreate(uint32_t guid, uint32_t* out, uint32_t outer) {
    note(0x001, 0, guid != 0, outer != 0);
    if (!out) return DSERR_INVALIDPARAM;
    if (const uint32_t e = fail(DSERR_GENERIC)) { *out = 0; return e; }
    g_ds.refs++;
    *out = (uint32_t)&g_ds;
    return DS_OK;
}
uint32_t __stdcall fake_timeSetEvent(uint32_t delay, uint32_t res, uint32_t cb, uint32_t user, uint32_t flags) {
    note(0x002, 0, delay, res, cb, user, flags);
    if (fail(1)) return 0;
    g_ds.timers_live++;
    return ++g_ds.timer_next;
}
uint32_t __stdcall fake_timeKillEvent(uint32_t id) {
    note(0x003, 0, id);
    if (id == 0 || id > g_ds.timer_next || !g_ds.timers_live) return 97;     // MMSYSERR_INVALPARAM
    g_ds.timers_live--;
    return 0;
}

// ---- for the generators ----------------------------------------------------------------------------------------
void fuzz_ds_reset(FuzzCase& c, uint32_t fail_rate, uint32_t seed) {
    make_vtables();
    memset(&g_ds, 0, sizeof g_ds - k_data);
    memset(g_ds.data, 0xcc, k_data);
    g_ds.vtbl = (uint32_t)g_ds_vtbl;
    g_ds.fail_seed = seed | 1;
    g_ds.fail_rate = fail_rate;
    g_ds.step_seed = seed * 2654435761u;
    c.regions.push_back({&g_ds, sizeof g_ds});
    c.region_names.push_back("the fake DirectSound");
}
uint32_t fuzz_ds_object() { return (uint32_t)&g_ds; }
// a buffer made directly (a setup's): its pointer, or 0
uint32_t fuzz_ds_buffer(uint32_t flags, uint32_t bytes, const uint8_t* format18) {
    FakeBuffer* b = new_buffer(flags, bytes, format18);
    return (uint32_t)b;
}
void fuzz_ds_set_status(uint32_t buffer, uint32_t status) { if (FakeBuffer* b = buf(buffer)) b->status = status; }
void fuzz_ds_set_fail_rate(uint32_t rate) { g_ds.fail_rate = rate; }
