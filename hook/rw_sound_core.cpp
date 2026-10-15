// bmport -- rewrites from the sound library (a DirectSound wrapper), its core: start-up and shut-down, the
// sound records' allocation, loading, the buffer fills, the streaming refill and deletion. The records, the
// globals and the COM helpers are described in sound_lib.h; playback and the utilities are elsewhere
// (rw_sound_play.cpp, rw_sound_util.cpp) and called here by their original addresses.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "sound_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline snd_sound* S(uint32_t p) { return (snd_sound*)p; }

uint32_t memset_(uint32_t p, uint32_t c, uint32_t n) { return watcall(game::memset_addr, p, c, n); }
uint32_t memcpy_(uint32_t d, uint32_t s, uint32_t n) { return watcall(game::memcpy_addr, d, s, n); }
uint32_t snd_malloc(uint32_t n) { return watcall(snd_proc_malloc, n); }
uint32_t snd_free(uint32_t p) { return watcall(snd_proc_free, p); }
uint32_t debug_print(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }
uint32_t debug_print0(uint32_t fmt) { return debug_print(1, &fmt); }
uint32_t debug_print2(uint32_t fmt, uint32_t a, uint32_t b) {
    const uint32_t args[3] = {fmt, a, b};
    return debug_print(3, args);
}
// "%s:%s\n" (the failing call, the DSERR name)
void print_dserr(uint32_t call, uint32_t name) { debug_print2(0x459b8f, call, name); }

// The file-I/O procs, with the registers the original leaves in the unused argument slots (the sound in the
// next free one): a hook that reads them sees the same values.
uint32_t io_close(snd_sound* s) { return watcall(s->io.close, (uint32_t)s->io.fd, u(s)); }
uint32_t io_tell(snd_sound* s) { return watcall(s->io.tell, (uint32_t)s->io.fd, u(s)); }
uint32_t io_read(snd_sound* s, uint32_t buf, uint32_t n) { return watcall(s->io.read, (uint32_t)s->io.fd, buf, n, u(s)); }
uint32_t io_seek(snd_sound* s, uint32_t off) { return watcall(s->io.seek, (uint32_t)s->io.fd, off, 0, u(s)); }
void callback_(snd_sound* s, uint32_t ev) { watcall(s->callback, s->cb_data, ev, u(s)); }

typedef uint32_t(__stdcall* DirectSoundCreate_f)(uint32_t guid, uint32_t out_ds, uint32_t outer);

// soundInit (eax and ebx ignored; edx = blocks per stream, ecx = block size, stack = sample rate):
// DirectSoundCreate (through the import thunk) into snd_dsound, SetCooperativeLevel(game window, exclusive),
// then the library is marked ready and the defaults stored before the primary buffer is created -- a failure
// there prints the DSERR name and exit(1) (falling through into the rest if exit returned, as written).
// GetCaps picks the primary format (16-bit / stereo when the card can), SetFormat (a failure only printed),
// GetFormat reads it back for the log; then sound_set_master_volume(0x7fff). 0, or 8 / 0x20 on the first two.
uint32_t soundInit_(uint32_t num_buffers, uint32_t data_size, uint32_t rate) {
    snd_buffer_desc desc;
    snd_wave_format fmt;
    snd_dscaps caps;
    uint32_t written = 0;
    uint32_t hr = ((DirectSoundCreate_f)game::DirectSoundCreate_addr)(0, 0x4617c0, 0);
    if (hr) {
        snd_dsound = 0;
        return snd_last_error = SND_ERR_DSOUND_CREATE;
    }
    hr = ds_set_cooperative_level(snd_dsound, snd_game_hwnd, SND_DSSCL_EXCLUSIVE);
    if (hr) return snd_last_error = SND_ERR_DSOUND;
    snd_sample_rate = rate;
    snd_initialized = 1;
    snd_fades_ready = 1;
    snd_default_data_size = data_size;
    snd_default_num_buffers = num_buffers;
    memset_(u(&desc), 0, sizeof desc);
    desc.size = sizeof desc;
    desc.flags = SND_DSBCAPS_PRIMARYBUFFER;
    desc.buffer_bytes = 0;
    desc.format = 0;
    hr = ds_create_sound_buffer(snd_dsound, u(&desc), 0x4617ac, 0);
    if (hr) {
        const uint32_t call = 0x459b7d;   // "CreateSoundBuffer"
        switch (hr) {
        case 0x8878000a: print_dserr(call, 0x459b6d); break;   // DSERR_ALLOCATED
        case 0x80070057: print_dserr(call, 0x459b96); break;   // DSERR_INVALIDPARAM
        case 0x8007000e: print_dserr(call, 0x459ba9); break;   // DSERR_OUTOFMEMORY
        case 0x80004001: print_dserr(call, 0x459bbb); break;   // DSERR_UNSUPPORTED
        case 0x88780064: print_dserr(call, 0x459bcd); break;   // DSERR_BADFORMAT
        case 0x80040110: print_dserr(call, 0x459bdd); break;   // DSERR_NOAGGREGATION
        case 0x887800aa: print_dserr(call, 0x459bf1); break;   // DSERR_UNINITIALIZED
        }
        watcall(game::exit_addr, 1);
    }
    memset_(u(&fmt), 0, sizeof fmt);
    memset_(u(&caps), 0, sizeof caps);
    caps.size = sizeof caps;
    hr = ds_get_caps(snd_dsound, u(&caps));
    if (hr == 0) {
        fmt.format_tag = 1;
        fmt.samples_per_sec = rate;
        fmt.bits_per_sample = (caps.flags & SND_DSCAPS_PRIMARY16BIT) ? 16 : 8;
        fmt.channels = (caps.flags & SND_DSCAPS_PRIMARYSTEREO) ? 2 : 1;
        fmt.block_align = (uint16_t)((int32_t)((uint32_t)fmt.channels * fmt.bits_per_sample) / 8);
        fmt.samples_per_sec = rate;
        fmt.avg_bytes_per_sec = rate * fmt.block_align;
        fmt.cb_size = 0;
        {
            const uint32_t args[4] = {0x459c05, fmt.bits_per_sample, fmt.channels, fmt.samples_per_sec};   // "...Setting primary buffer to..."
            debug_print(4, args);
        }
        hr = dsb_set_format(snd_primary_buffer, u(&fmt));
        if (hr) {
            const uint32_t args[2] = {0x459c49, rate};   // "soundInit: Couldn't change rate to %d\n"
            debug_print(2, args);
            const uint32_t call = 0x459c70;   // "SetFormat"
            switch (hr) {
            case 0x88780064: print_dserr(call, 0x459bcd); break;   // DSERR_BADFORMAT
            case 0x88780032: print_dserr(call, 0x459c7a); break;   // DSERR_INVALIDCALL
            case 0x80070057: print_dserr(call, 0x459b96); break;   // DSERR_INVALIDPARAM
            case 0x8007000e: print_dserr(call, 0x459ba9); break;   // DSERR_OUTOFMEMORY
            case 0x88780046: print_dserr(call, 0x459c8c); break;   // DSERR_PRIOLEVELNEEDED
            case 0x80004001: print_dserr(call, 0x459bbb); break;   // DSERR_UNSUPPORTED
            }
        } else {
            hr = dsb_get_format(snd_primary_buffer, u(&fmt), sizeof fmt, u(&written));
            if (hr == 0) {
                const uint32_t args[4] = {0x459ca2, fmt.bits_per_sample, fmt.channels, fmt.samples_per_sec};   // "...settings set to..."
                debug_print(4, args);
            } else {
                debug_print0(0x459ceb);   // "soundInit: Couldn't read new settings\n"
            }
        }
    } else {
        debug_print0(0x459d12);   // "soundInit: Error getting primary buffer parameters\n"
    }
    watcall(game::sound_set_master_volume_addr, 0x7fff);
    return snd_last_error = SND_ERR_OK;
}

// sound_exit (eax ignored): every sound deleted and the fade timer stopped, the fade free list freed, the
// primary buffer and the IDirectSound Released (each when set) and cleared, snd_initialized cleared. 0.
uint32_t sound_exit_() {
    watcall(game::sound_delete_all_stop_timer_addr);
    while (snd_fade_free_list) {
        const uint32_t next = u(snd_fade_free_list->next);
        snd_free(u(snd_fade_free_list));
        snd_fade_free_list = (snd_fade*)next;
    }
    if (snd_primary_buffer) {
        dsb_release(snd_primary_buffer);
        snd_primary_buffer = 0;
    }
    if (snd_dsound) {
        ds_release(snd_dsound);
        snd_dsound = 0;
    }
    snd_initialized = 0;
    return snd_last_error = SND_ERR_OK;
}

// sound_allocate (eax = type, edx = flags): a zeroed record (malloc not checked) with the default I/O table, its
// own zeroed wave format (PCM, mono, 8/16-bit, snd_sample_rate), the defaults, the DSBUFFERDESC flags from
// flags/type, LOOP -> looping forever; linked at the head of snd_list (sound_link). The record; snd_last_error
// is not touched.
uint32_t sound_allocate_(uint32_t type, uint32_t flags) {
    const uint32_t p = snd_malloc(sizeof(snd_sound));
    memset_(p, 0, sizeof(snd_sound));
    snd_sound* const s = S(p);
    for (int i = 0; i < 8; i++) ((uint32_t*)p)[i] = ((const uint32_t*)0x45bd8c)[i];
    const uint32_t f = snd_malloc(sizeof(snd_wave_format));
    memset_(f, 0, sizeof(snd_wave_format));
    snd_wave_format* const w = (snd_wave_format*)f;
    w->format_tag = 1;
    w->channels = 1;
    w->bits_per_sample = (flags & SND_FLAG_16BIT) ? 16 : 8;
    if (!(flags & SND_FLAG_VOLUME)) flags |= SND_FLAG_VOLUME;
    w->samples_per_sec = snd_sample_rate;
    w->block_align = (uint16_t)((int32_t)((uint32_t)w->bits_per_sample * w->channels) / 8);
    w->avg_bytes_per_sec = snd_sample_rate * w->block_align;
    w->cb_size = 0;
    s->bytes_played = 0;
    s->dsound_buffer = 0;
    s->flags = flags;
    s->type = type;
    s->status = 0;
    s->desc.size = sizeof(snd_buffer_desc);
    s->data_size = snd_default_data_size;
    s->num_buffers = snd_default_num_buffers;
    s->read_limit = s->num_buffers * s->data_size;
    s->desc.flags = SND_DSBCAPS_DEFAULT;
    if (flags & SND_FLAG_VOLUME) s->desc.flags |= SND_DSBCAPS_CTRLVOLUME;
    if (flags & SND_FLAG_PAN) s->desc.flags |= SND_DSBCAPS_CTRLPAN;
    if (flags & SND_FLAG_FREQUENCY) s->desc.flags |= SND_DSBCAPS_CTRLFREQUENCY;
    if (type & SND_TYPE_MEMORY) s->desc.flags |= SND_DSBCAPS_STATIC;
    s->desc.format = w;
    if (type & SND_TYPE_LOOP) {
        s->flags |= SND_FLAG_LOOPING;
        s->loops = -1;
    } else {
        s->loops = 0;
    }
    s->loop_start = 0;
    s->loop_end = -1;
    s->min_read_buffer = 1;
    s->volume = 0x7fff;
    watcall(game::sound_link_addr, p);
    return p;
}

// sound_set_stream_buffers (eax = sound, edx = blocks, ebx = block size): stores both. read_limit is
// "updated" with the OLD num_buffers * data_size only when it already equals that (a no-op write, as written).
uint32_t sound_set_stream_buffers_(uint32_t sp, uint32_t num_buffers, uint32_t data_size) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    if (!sp) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const s = S(sp);
    if (s->num_buffers * s->data_size == s->read_limit) s->read_limit = s->num_buffers * s->data_size;
    s->num_buffers = num_buffers;
    s->data_size = data_size;
    return snd_last_error = SND_ERR_OK;
}

// sound_load (eax = sound, edx = file name): name -> mangler -> io.open(name, 0x200) (-1: SND_ERR_OPEN, nothing
// stored); file_size = io.filelength. Streamed: a non-looping stream gets LOOPING | STREAM_ONCE (the ring loops),
// and the first read is min(file size, num_buffers * data_size), a short file rounded up to whole blocks;
// otherwise the sound is made a memory sound and the whole file read. A short read is tiled from the start
// (LOOPING without STREAM_ONCE: a 0-byte read loops forever) or padded with zeros. Then sound_set_data, the
// temporary freed, and a memory sound's file closed (fd -1) or a stream's refill block malloc'd (+0x20).
// The result is sound_set_data's.
uint32_t sound_load_(uint32_t sp, uint32_t name) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    if (!sp) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const s = S(sp);
    const uint32_t mangled = watcall(snd_name_mangler, name, 0x200);
    const int32_t fd = (int32_t)watcall(s->io.open, mangled, 0x200, sp);   // (edx: the mode the mangler kept)
    if (fd == -1) return snd_last_error = SND_ERR_OPEN;
    uint32_t size = watcall(s->io.filelength, (uint32_t)fd, sp);
    s->file_size = size;
    if (s->type & SND_TYPE_STREAMED) {
        if (!(s->flags & SND_FLAG_LOOPING)) *(uint16_t*)(sp + 0x3c) |= (uint16_t)(SND_FLAG_LOOPING | SND_FLAG_STREAM_ONCE);
        if (s->data_size * s->num_buffers < size) {
            size = s->data_size * s->num_buffers;
        } else if (size / s->data_size * s->data_size != size) {
            size = s->data_size * (size / s->data_size + 1);
        }
    } else {
        *(uint8_t*)(sp + 0x44) &= (uint8_t)~SND_TYPE_STREAMED;
        *(uint8_t*)(sp + 0x44) |= SND_TYPE_MEMORY;
    }
    s->io.fd = fd;
    const uint32_t buf = snd_malloc(size);
    const uint32_t got = watcall(s->io.read, (uint32_t)fd, buf, size, sp);
    if (got != size) {
        if ((s->flags & SND_FLAG_LOOPING) && !(s->flags & SND_FLAG_STREAM_ONCE)) {
            uint32_t pos = got, dst = buf + got;
            while (pos < size) {
                if (size - pos > got) {
                    memcpy_(dst, buf, got);
                    dst += got;
                    pos += got;
                } else {
                    memcpy_(dst, buf, size - pos);
                    break;
                }
            }
        } else {
            memset_(buf + got, 0, size - got);
        }
    }
    const uint32_t r = watcall(game::sound_set_data_addr, sp, buf, size);
    snd_free(buf);
    if (s->type & SND_TYPE_MEMORY) {
        watcall(s->io.close, (uint32_t)fd, sp);
        s->io.fd = -1;
    } else {
        s->data = (uint8_t*)snd_malloc(s->data_size);
    }
    return r;
}

// sound_rewind (eax = sound): SetCurrentPosition(0); on success DONE is cleared. 0, or BAD_ARG (no sound or
// buffer) / SND_ERR_DSOUND.
uint32_t sound_rewind_(uint32_t sp) {
    if (!sp || !S(sp)->dsound_buffer) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const s = S(sp);
    if (dsb_set_current_position(s->dsound_buffer, 0)) return snd_last_error = SND_ERR_DSOUND;
    *(uint8_t*)(sp + 0x40) &= (uint8_t)~SND_STATUS_DONE;
    return snd_last_error = SND_ERR_OK;
}

// sound_buffer_fill (eax = sound, edx = data, ebx = bytes; nothing checked): Lock(0, bytes, FROMWRITECURSOR)
// (BUFFERLOST: Restore and one retry), both parts copied from the data, Unlock. 0 or SND_ERR_DSOUND (a failed
// Lock is not unlocked).
uint32_t sound_buffer_fill_(uint32_t sp, uint32_t data, uint32_t bytes) {
    snd_sound* const s = S(sp);
    uint32_t p1 = 0, b1 = 0, p2 = 0, b2 = 0;   // (written by Lock; uninitialised in the original)
    uint32_t hr = dsb_lock(s->dsound_buffer, 0, bytes, u(&p1), u(&b1), u(&p2), u(&b2), SND_DSBLOCK_FROMWRITECURSOR);
    if (hr == SND_DSERR_BUFFERLOST) {
        dsb_restore(s->dsound_buffer);
        hr = dsb_lock(s->dsound_buffer, 0, bytes, u(&p1), u(&b1), u(&p2), u(&b2), SND_DSBLOCK_FROMWRITECURSOR);
    }
    if (hr) return snd_last_error = SND_ERR_DSOUND;
    memcpy_(p1, data, b1);
    if (p2) memcpy_(p2, data + b1, b2);
    if (dsb_unlock(s->dsound_buffer, p1, b1, p2, b2)) return snd_last_error = SND_ERR_DSOUND;
    return snd_last_error = SND_ERR_OK;
}

// sound_set_data (eax = sound, edx = data, ebx = bytes): the first time, buffer_bytes = bytes and
// CreateSoundBuffer(+0x28 descriptor -> +0x24) (a failure: SND_ERR_DSOUND); then sound_buffer_fill's result.
uint32_t sound_set_data_(uint32_t sp, uint32_t data, uint32_t bytes) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    if (!sp) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const s = S(sp);
    if (s->dsound_buffer == 0) {
        s->desc.buffer_bytes = bytes;
        if (ds_create_sound_buffer(snd_dsound, sp + 0x28, sp + 0x24, 0)) return snd_last_error = SND_ERR_DSOUND;
    }
    return watcall(game::sound_buffer_fill_addr, sp, data, bytes);
}

// sound_refresh_buffers (eax = sound; a stream): nothing once END is set. From the play cursor: bytes_played
// advanced (wrapping the ring), the end detected (STREAM_ONCE: by bytes_played >= file_size, or with
// END_BY_EOF by EOF), then the blocks behind the cursor since last_update -- capped by read_limit, at least
// min_read_buffer (signed) -- are Locked and refilled one block at a time: zeros after EOF; else a read
// (clipped at loop_end) whose short count either seeks back to loop_start (loops -1 or counting down; the
// callback gets SND_EVENT_LOOPED) and keeps reading, or (no loops left) ends looping with one more read, or
// (not looping / STREAM_ONCE) pads with zeros and sets EOF. Each block is copied into the locked parts. Unlock,
// last_update = the cursor's block. Quirks: the BUFFERLOST retry Lock sizes with snd_default_data_size; a short
// lock below min_read_buffer returns WITHOUT Unlock; the write cursor is ignored. EAX: see the returns.
uint32_t sound_refresh_buffers_(uint32_t sp) {
    snd_sound* const s = S(sp);
    if (s->flags & SND_FLAG_END) return sp;
    uint32_t play = 0, write = 0;
    uint32_t hr = dsb_get_current_position(s->dsound_buffer, u(&play), u(&write));
    if (hr) return hr;
    if (s->last_position <= play) s->bytes_played += play - s->last_position;
    else s->bytes_played += s->data_size * s->num_buffers - s->last_position + play;
    if (s->flags & SND_FLAG_STREAM_ONCE) {
        if (!(s->type & SND_TYPE_END_BY_EOF)) {
            if (s->bytes_played >= s->file_size) *(uint16_t*)(sp + 0x3c) |= (uint16_t)(SND_FLAG_END | SND_FLAG_EOF);
        } else if (s->flags & SND_FLAG_EOF) {
            *(uint8_t*)(sp + 0x3c) |= (uint8_t)SND_FLAG_END;
        }
    }
    s->last_position = play;
    while (s->bytes_played > s->file_size) s->bytes_played -= s->file_size;
    const uint32_t cur = play / s->data_size;
    if (s->last_update == cur) return cur;
    uint32_t nblocks;
    if (s->last_update < cur) nblocks = cur - s->last_update;
    else nblocks = cur + (s->num_buffers - s->last_update);
    if (nblocks * s->data_size >= s->read_limit) nblocks = (s->read_limit + s->data_size - 1) / s->data_size;
    if ((int32_t)nblocks < s->min_read_buffer) return nblocks;
    uint32_t p1 = 0, b1 = 0, p2 = 0, b2 = 0;   // (written by Lock; uninitialised in the original)
    hr = dsb_lock(s->dsound_buffer, s->last_update * s->data_size, nblocks * s->data_size, u(&p1), u(&b1), u(&p2), u(&b2), 0);
    if (hr == SND_DSERR_BUFFERLOST) {
        dsb_restore(s->dsound_buffer);
        hr = dsb_lock(s->dsound_buffer, s->last_update * s->data_size, nblocks * snd_default_data_size, u(&p1), u(&b1), u(&p2), u(&b2), 0);
    }
    if (hr) return hr;
    if (b1 + b2 != nblocks * s->data_size) {
        {
            const uint32_t args[7] = {0x459a80, nblocks * s->data_size, nblocks, s->data_size, b1 + b2, b1, b2};   // "locked memory region not big enough..."
            debug_print(7, args);
        }
        debug_print2(0x459acc, nblocks, (b1 + b2) / s->data_size);   // "Resetting readBuffers from %d to %d\n"
        nblocks = (b1 + b2) / s->data_size;
        if ((int32_t)nblocks < s->min_read_buffer) return debug_print0(0x459af1);   // "No longer above read buffer size..." (still locked)
    }
    uint32_t dst = p1, room = b1;
    while (--nblocks != (uint32_t)-1) {
        uint32_t got;
        if (s->flags & SND_FLAG_EOF) {
            got = s->data_size;
            memset_(u(s->data), 0, s->data_size);
        } else {
            if (s->loop_end != -1) {
                const uint32_t pos = io_tell(s);
                if (pos + s->data_size > (uint32_t)s->loop_end) got = io_read(s, u(s->data), (uint32_t)s->loop_end - pos);
                else got = io_read(s, u(s->data), s->data_size);
            } else {
                got = io_read(s, u(s->data), s->data_size);
            }
            if (got < s->data_size) {
                if (!(s->flags & SND_FLAG_LOOPING) || (s->flags & SND_FLAG_STREAM_ONCE)) {
                    memset_(u(s->data) + got, 0, s->data_size - got);
                    *(uint8_t*)(sp + 0x3d) |= (uint8_t)(SND_FLAG_EOF >> 8);
                    got = s->data_size;
                } else {
                    while (got < s->data_size) {
                        if (s->loops == -1 || s->loops > 0) {
                            if (s->loops != -1) s->loops--;
                            io_seek(s, s->loop_start);
                            if (s->callback) callback_(s, SND_EVENT_LOOPED);
                        } else {
                            *(uint8_t*)(sp + 0x3c) &= (uint8_t)~SND_FLAG_LOOPING;
                            s->loop_end = -1;
                            s->loop_start = 0;
                            s->loops = 0;
                            got += io_read(s, u(s->data) + got, s->data_size - got);
                            break;
                        }
                        uint32_t want;
                        if (s->loop_end != -1) {
                            const uint32_t pos = io_tell(s);
                            if (pos + got + s->data_size > (uint32_t)s->loop_end) want = (uint32_t)s->loop_end - pos - got;
                            else want = s->data_size - got;
                        } else {
                            want = s->data_size - got;
                        }
                        const uint32_t n = io_read(s, u(s->data) + got, want);
                        got += n;
                        if ((int32_t)n < (int32_t)want) break;
                    }
                }
            }
        }
        if (got <= room) {
            memcpy_(dst, u(s->data), got);
            dst += got;
            room -= got;
        } else {
            if (room) memcpy_(dst, u(s->data), room);
            if (p2) {
                memcpy_(p2, u(s->data) + room, got - room);
                dst = p2 + got - room;
                room = b2 - (got - room);
            } else {
                debug_print0(0x459b1e);   // "Hm, no second write pointer, ..."
            }
        }
    }
    dsb_unlock(s->dsound_buffer, p1, b1, p2, b2);
    s->last_update = cur;
    return cur;
}

// sound_delete_internal (eax = sound; not checked): its fade removed; with a buffer, a playing sound stopped
// (sound_stop) and its callback fired once (SND_EVENT_DONE, then cleared), the buffer Released; the refill
// block and the wave format freed, the record unlinked from snd_list and freed. EAX: the free proc's.
uint32_t sound_delete_internal_(uint32_t sp) {
    snd_sound* const s = S(sp);
    watcall(game::sound_remove_fade_addr, sp);
    if (s->dsound_buffer) {
        if (watcall(game::sound_is_playing_addr, sp)) {
            watcall(game::sound_stop_addr, sp);
            if (s->callback) {
                callback_(s, SND_EVENT_DONE);
                s->callback = 0;
            }
        }
        dsb_release(s->dsound_buffer);
        s->dsound_buffer = 0;
    }
    if (s->data) {
        snd_free(u(s->data));
        s->data = 0;
    }
    const uint32_t f = u(s->desc.format);
    if (f) snd_free(f);
    if (s->next) s->next->prev = s->prev;
    if (s->prev) s->prev->next = s->next;
    else snd_list = s->next;
    return snd_free(sp);
}

// sound_delete (eax = sound): an open file closed (fd -1), then sound_delete_internal. 0 or BAD_ARG.
uint32_t sound_delete_(uint32_t sp) {
    if (!sp) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const s = S(sp);
    if (s->io.fd != -1) {
        io_close(s);
        s->io.fd = -1;
    }
    watcall(game::sound_delete_internal_addr, sp);
    return snd_last_error = SND_ERR_OK;
}

// sound_delete_all: sound_delete on the head of snd_list until it is empty. EAX: the caller's when the list
// was empty, else the last sound_delete's.
uint32_t sound_delete_all_(uint32_t eax_in) {
    uint32_t r = eax_in;
    while (snd_list) r = watcall(game::sound_delete_addr, u(snd_list));
    return r;
}

// sound_delete_all_stop_timer: deletes every sound (the head's next saved first and stored back as the head),
// then stops the fade timer if it runs (sound_timer_stop(&snd_fade_timer)). EAX: the timer stop's, else 0
// (the last saved next), or the caller's when the list was empty.
uint32_t sound_delete_all_stop_timer_(uint32_t eax_in) {
    uint32_t r = eax_in;
    while (snd_list) {
        const uint32_t next = u(snd_list->next);
        watcall(game::sound_delete_addr, u(snd_list));
        snd_list = (snd_sound*)next;
        r = next;
    }
    if (snd_fade_timer != -1) r = watcall(game::sound_timer_stop_addr, 0x45bd78);
    return r;
}

// sound_set_looping (eax = sound, edx = loops, its low 16 bits): non-zero -> LOOPING and loops = the 16-bit
// count ZERO-extended (-1 becomes 0xffff); zero -> looping off, loop points reset. 0 or BAD_ARG.
uint32_t sound_set_looping_(uint32_t sp, uint32_t loops) {
    if (!sp) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const s = S(sp);
    if ((uint16_t)loops) {
        *(uint8_t*)(sp + 0x3c) |= (uint8_t)SND_FLAG_LOOPING;
        s->loops = (int32_t)(uint16_t)loops;
    } else {
        *(uint8_t*)(sp + 0x3c) &= (uint8_t)~SND_FLAG_LOOPING;
        s->loops = 0;
        s->loop_end = -1;
        s->loop_start = 0;
    }
    return snd_last_error = SND_ERR_OK;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(soundInit) { return soundInit_(a.edx, a.ecx, a.stack[0]); }
ADAPTER(sound_exit) { (void)a; return sound_exit_(); }
ADAPTER(sound_allocate) { return sound_allocate_(a.eax, a.edx); }
ADAPTER(sound_set_stream_buffers) { return sound_set_stream_buffers_(a.eax, a.edx, a.ebx); }
ADAPTER(sound_load) { return sound_load_(a.eax, a.edx); }
ADAPTER(sound_rewind) { return sound_rewind_(a.eax); }
ADAPTER(sound_buffer_fill) { return sound_buffer_fill_(a.eax, a.edx, a.ebx); }
ADAPTER(sound_set_data) { return sound_set_data_(a.eax, a.edx, a.ebx); }
ADAPTER(sound_refresh_buffers) { return sound_refresh_buffers_(a.eax); }
ADAPTER(sound_delete) { return sound_delete_(a.eax); }
ADAPTER(sound_delete_internal) { return sound_delete_internal_(a.eax); }
ADAPTER(sound_delete_all) { return sound_delete_all_(a.eax); }
ADAPTER(sound_delete_all_stop_timer) { return sound_delete_all_stop_timer_(a.eax); }
ADAPTER(sound_set_looping) { return sound_set_looping_(a.eax, a.edx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_sound(const WatcomArgs& a, PortRegion* r, int max) {        // the sound record (eax)
    if (!a.eax || max < 1) return 0;
    r[0] = {(void*)a.eax, sizeof(snd_sound)};
    return 1;
}
static int fp_sound_heap(const WatcomArgs& a, PortRegion* r, int max) {   // the record, the heap
    const int n = fp_sound(a, r, max);
    return n + heap_footprint(a, r + n, max - n);
}
static int fp_refresh(const WatcomArgs& a, PortRegion* r, int max) {      // the record, its refill block, the heap
    int n = fp_sound(a, r, max);
    const snd_sound* const s = (const snd_sound*)a.eax;
    if (n && s->data && n < max) r[n++] = {(void*)s->data, s->data_size};
    return n + heap_footprint(a, r + n, max - n);
}

// (everything that reaches DirectSound, the timer or exit() is not shadowed; set_stream_buffers and
// set_looping only touch the record)
PORT_FN(soundInit, soundInit_in, 4, fp_heap, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(sound_exit, sound_exit_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_allocate, sound_allocate_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_set_stream_buffers, sound_set_stream_buffers_in, 0, fp_sound, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_load, sound_load_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_rewind, sound_rewind_in, 0, fp_sound, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_buffer_fill, sound_buffer_fill_in, 0, 0, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_set_data, sound_set_data_in, 0, fp_sound, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_refresh_buffers, sound_refresh_buffers_in, 0, fp_refresh, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_delete, sound_delete_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_delete_internal, sound_delete_internal_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_delete_all, sound_delete_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_delete_all_stop_timer, sound_delete_all_stop_timer_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_looping, sound_set_looping_in, 0, fp_sound, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
