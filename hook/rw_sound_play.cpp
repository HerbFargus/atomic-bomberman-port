// bmport -- rewrites from the sound library (see sound_lib.h): playing, stopping, pausing and resuming a sound,
// the per-tick service (soundContinue and its all-sounds loops), volume / pan / position, the winmm fade timer
// and the fades it steps.
//
// Every DirectSound call goes through the header's vtable helpers in the original's order; the winmm calls go
// through their IAT slots (0x4a71e4 timeSetEvent, 0x4a71e0 timeKillEvent). sound_fade_tick runs on the winmm
// timer thread in the game (sound_timer_callback -> dwUser).
//
// Left to the x87 path: sound_volume_to_directsound 0x41a454 (all of it) and sound_get_volume 0x41a614 (its
// GetVolume -> volume conversion is pow/x87); both are called here by their addresses.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "sound_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
typedef uint32_t(__stdcall* timeSetEvent_f)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint32_t(__stdcall* timeKillEvent_f)(uint32_t);
#define iat_timeSetEvent  G(timeSetEvent_f, 0x4a71e4)
#define iat_timeKillEvent G(timeKillEvent_f, 0x4a71e0)

inline uint32_t set_err(uint32_t e) { snd_last_error = e; return snd_last_error; }
inline bool no_buffer(const snd_sound* s) { return s == 0 || s->dsound_buffer == 0; }
void debug_print1(uint32_t fmt, uint32_t a) {
    const uint32_t args[2] = {fmt, a};
    cdecl_call(game::gnw_debug_print_addr, 2, args);
}

// sound_play 0x419d88: rewinds a DONE sound, re-applies its volume, Play (looping when FLAG_LOOPING; the
// HRESULT is kept), then GetCurrentPosition (result ignored) and last_update = play cursor / data_size
// (unsigned; data_size 0 faults). Play ok: PLAYING, ++snd_num_playing, 0; else 0x20.
uint32_t sound_play_(snd_sound* s) {
    if (no_buffer(s)) return set_err(SND_ERR_BAD_ARG);
    if (watcall(game::sound_done_addr, u(s))) watcall(game::sound_rewind_addr, u(s));
    watcall(game::sound_set_volume_addr, u(s), (uint32_t)s->volume);
    uint32_t hr;
    if (s->flags & SND_FLAG_LOOPING) hr = dsb_play(s->dsound_buffer, 0, 0, SND_DSBPLAY_LOOPING);
    else hr = dsb_play(s->dsound_buffer, 0, 0, 0);
    uint32_t play = 0, write = 0;   // (the original's are uninitialised: a failing call leaves stack garbage)
    dsb_get_current_position(s->dsound_buffer, u(&play), u(&write));
    s->last_update = play / s->data_size;
    if (hr != 0) return set_err(SND_ERR_DSOUND);
    *(uint8_t*)((uint8_t*)s + 0x40) |= SND_STATUS_PLAYING;
    snd_num_playing++;
    return set_err(SND_ERR_OK);
}

// sound_stop 0x419ec9: not PLAYING (sound_is_playing) -> 0x1b; Stop ok: PLAYING cleared, --snd_num_playing.
uint32_t sound_stop_(snd_sound* s) {
    if (no_buffer(s)) return set_err(SND_ERR_BAD_ARG);
    if (!watcall(game::sound_is_playing_addr, u(s))) return set_err(SND_ERR_NOT_PLAYING);
    if (dsb_stop(s->dsound_buffer) != 0) return set_err(SND_ERR_DSOUND);
    *(uint8_t*)((uint8_t*)s + 0x40) &= (uint8_t)~SND_STATUS_PLAYING;
    snd_num_playing--;
    return set_err(SND_ERR_OK);
}

// sound_pause 0x41a9ce: a null sound / buffer sets 0x16 and carries on (quirk). Not playing 0x1b, already
// paused 0x1c; GetCurrentPosition ok: pause_pos = play cursor, PAUSED, then sound_stop's result.
uint32_t sound_pause_(snd_sound* s) {
    if (!snd_initialized) return set_err(SND_ERR_NOT_INIT);
    if (no_buffer(s)) snd_last_error = SND_ERR_BAD_ARG;
    if (!watcall(game::sound_is_playing_addr, u(s))) return set_err(SND_ERR_NOT_PLAYING);
    if (watcall(game::sound_is_paused_addr, u(s))) return set_err(SND_ERR_ALREADY_PAUSED);
    uint32_t play, write;
    if (dsb_get_current_position(s->dsound_buffer, u(&play), u(&write)) != 0) return set_err(SND_ERR_DSOUND);
    s->pause_pos = play;
    *(uint8_t*)((uint8_t*)s + 0x40) |= SND_STATUS_PAUSED;
    return watcall(game::sound_stop_addr, u(s));
}

// sound_resume 0x41aab8: the same null quirk. Playing or not paused 0x1d; SetCurrentPosition(pause_pos) ok:
// PAUSED cleared, pause_pos 0, then sound_play's result.
uint32_t sound_resume_(snd_sound* s) {
    if (!snd_initialized) return set_err(SND_ERR_NOT_INIT);
    if (no_buffer(s)) snd_last_error = SND_ERR_BAD_ARG;
    if (watcall(game::sound_is_playing_addr, u(s))) return set_err(SND_ERR_NOT_PAUSED);
    if (!watcall(game::sound_is_paused_addr, u(s))) return set_err(SND_ERR_NOT_PAUSED);
    if (dsb_set_current_position(s->dsound_buffer, s->pause_pos) != 0) return set_err(SND_ERR_DSOUND);
    *(uint8_t*)((uint8_t*)s + 0x40) &= (uint8_t)~SND_STATUS_PAUSED;
    s->pause_pos = 0;
    return watcall(game::sound_play_addr, u(s));
}

// soundContinue 0x41a024: not PLAYING, or PAUSED: 0. DONE: 0x20. GetStatus fails: "Error in soundContinue,
// %x" and 0x20. Still playing (status & 5, END not set): streamed sounds refresh (paused ones nothing).
// Finished: unless PAUSED, callback(cb_data, 1) (EBX = the sound, ECX the caller's) then cleared; an
// AUTO_DELETE sound is deleted, otherwise DONE and PLAYING dropped (--snd_num_playing). Then 0.
uint32_t soundContinue_(snd_sound* s, uint32_t ecx_in) {
    if (no_buffer(s)) return set_err(SND_ERR_BAD_ARG);
    if (!(s->status & SND_STATUS_PLAYING) || (s->status & SND_STATUS_PAUSED)) return set_err(SND_ERR_OK);
    if (s->status & SND_STATUS_DONE) return set_err(SND_ERR_DSOUND);
    uint32_t st;
    const uint32_t hr = dsb_get_status(s->dsound_buffer, u(&st));
    if (hr != 0) {
        debug_print1(0x459d46, hr);   // "Error in soundContinue, %x\n"
        return set_err(SND_ERR_DSOUND);
    }
    if ((*(uint8_t*)((uint8_t*)s + 0x3c) & SND_FLAG_END) || !(st & 5)) {
        if (!(s->status & SND_STATUS_PAUSED)) {
            if (s->callback) {
                watcall(s->callback, s->cb_data, SND_EVENT_DONE, u(s), ecx_in);
                s->callback = 0;
            }
            if (s->type & SND_TYPE_AUTO_DELETE) {
                s->callback = 0;
                watcall(game::sound_delete_addr, u(s));
            } else {
                *(uint8_t*)((uint8_t*)s + 0x40) |= SND_STATUS_DONE;
                if (s->status & SND_STATUS_PLAYING) snd_num_playing--;
                *(uint8_t*)((uint8_t*)s + 0x40) &= (uint8_t)~SND_STATUS_PLAYING;
            }
        }
    } else if (!(s->status & SND_STATUS_PAUSED) && (s->type & SND_TYPE_STREAMED)) {
        watcall(game::sound_refresh_buffers_addr, u(s));
    }
    return set_err(SND_ERR_OK);
}

// sound_continue_all 0x41b919: soundContinue on every sound (next read first; results ignored). EAX: 0.
uint32_t sound_continue_all_(uint32_t ecx_in) {
    snd_sound* s = snd_list;
    while (s) {
        snd_sound* const next = s->next;
        watcall(game::soundContinue_addr, u(s), 0, 0, ecx_in);
        s = next;
    }
    return 0;
}

// sound_update 0x41b961: the ticker; sound_continue_all's EAX.
uint32_t sound_update_(uint32_t ecx_in) { return watcall(game::sound_continue_all_addr, 0, 0, 0, ecx_in); }

// soundPauseAll 0x41ba31: sound_pause on every sound; a failure logs "soundPauseAll: %s" with
// sound_error_string(-1). 0.
uint32_t soundPauseAll_() {
    snd_sound* s = snd_list;
    while (s) {
        snd_sound* const next = s->next;
        if (watcall(game::sound_pause_addr, u(s)))
            debug_print1(0x459de5, watcall(game::sound_error_string_addr, 0xffffffff));
        s = next;
    }
    return 0;
}

// soundPauseFadeAll 0x41ba99 (eax = duration, edx = target): sound_fade_and_pause on every sound; failures
// log "soundPauseFadeAll: %s" with sound_error_string(-1). 0.
uint32_t soundPauseFadeAll_(uint32_t duration, uint32_t target) {
    snd_sound* s = snd_list;
    while (s) {
        snd_sound* const next = s->next;
        if (watcall(game::sound_fade_and_pause_addr, u(s), duration, target))
            debug_print1(0x459df8, watcall(game::sound_error_string_addr, 0xffffffff));
        s = next;
    }
    return 0;
}

// sound_resume_all 0x41bb0b: sound_resume on every sound (results ignored). 0.
uint32_t sound_resume_all_() {
    snd_sound* s = snd_list;
    while (s) {
        snd_sound* const next = s->next;
        watcall(game::sound_resume_addr, u(s));
        s = next;
    }
    return 0;
}

// sound_set_volume 0x41a50d: volume (+0x4c) stored BEFORE the null check (a null sound writes address 0x4c);
// SetVolume(sound_volume_to_directsound(volume * master / 0x7fff), signed, the product wraps). 0 or 0x20.
uint32_t sound_set_volume_(snd_sound* s, int32_t volume) {
    if (!snd_initialized) return set_err(SND_ERR_NOT_INIT);
    *(volatile int32_t*)(u(s) + 0x4c) = volume;
    if (no_buffer(s)) return set_err(SND_ERR_BAD_ARG);
    const int32_t scaled = (int32_t)((uint32_t)snd_master_volume * (uint32_t)volume) / 0x7fff;
    const uint32_t ds = watcall(game::sound_volume_to_directsound_addr, (uint32_t)scaled);
    const uint32_t hr = dsb_set_volume(s->dsound_buffer, ds);
    return set_err(hr == 0 ? SND_ERR_OK : SND_ERR_DSOUND);
}

// sound_set_pan 0x41a729: SetPan(low 16 bits of pan * 20000 / 0xffff - 10000). 0 or 0x20.
uint32_t sound_set_pan_(snd_sound* s, uint32_t pan) {
    if (!snd_initialized) return set_err(SND_ERR_NOT_INIT);
    if (no_buffer(s)) return set_err(SND_ERR_BAD_ARG);
    const int32_t p = (int32_t)((uint32_t)(uint16_t)pan * 0x4e20) / 0xffff - 0x2710;
    const uint32_t hr = dsb_set_pan(s->dsound_buffer, (uint32_t)p);
    return set_err(hr == 0 ? SND_ERR_OK : SND_ERR_DSOUND);
}

// sound_get_position 0x41b0df: GetCurrentPosition's play cursor (HRESULT ignored; no buffer check, so a
// sound without one crashes); streamed: bytes_played + the cursor's advance since last_position (wrapping
// the ring when it went backwards). snd_last_error is left alone on success.
uint32_t sound_get_position_(snd_sound* s) {
    if (!snd_initialized) return set_err(SND_ERR_NOT_INIT);
    if (!s) return set_err(SND_ERR_BAD_ARG);
    uint32_t play = 0, write = 0;   // (uninitialised in the original)
    dsb_get_current_position(s->dsound_buffer, u(&play), u(&write));
    if (s->type & SND_TYPE_STREAMED) {
        if (play > s->last_position) play = s->bytes_played + (play - s->last_position);
        else play = s->data_size * s->num_buffers + s->bytes_played + play - s->last_position;
    }
    return play;
}

// sound_set_position 0x41b1a3: memory sounds: SetCurrentPosition(pos). Streamed: block = (pos / data_size) %
// num_buffers, SetCurrentPosition(block * data_size + pos % data_size) (result ignored), then the FILE is
// seeked to block * data_size (not pos) and one block read into the scratch buffer (+0x20); a short read
// seeks to 0 and reads the rest after it (the memset branch is dead: the sound is streamed). bytes_played =
// pos, last_update = the next block (0 past the ring), soundContinue. The scratch is never written to the
// DirectSound buffer. 0. ECX = the sound through the I/O calls and soundContinue.
uint32_t sound_set_position_(snd_sound* s, uint32_t pos) {
    if (!snd_initialized) return set_err(SND_ERR_NOT_INIT);
    if (no_buffer(s)) return set_err(SND_ERR_BAD_ARG);
    if (s->type & SND_TYPE_STREAMED) {
        const uint32_t block = (pos / s->data_size) % s->num_buffers;
        const uint32_t off = pos % s->data_size;
        dsb_set_current_position(s->dsound_buffer, block * s->data_size + off);
        watcall(s->io.seek, (uint32_t)s->io.fd, block * s->data_size, 0, u(s));
        const uint32_t n = watcall(s->io.read, (uint32_t)s->io.fd, u(s->data), s->data_size, u(s));
        if (n < s->data_size) {
            if (s->type & SND_TYPE_STREAMED) {
                watcall(s->io.seek, (uint32_t)s->io.fd, 0, 0, u(s));
                watcall(s->io.read, (uint32_t)s->io.fd, u(s->data) + n, s->data_size - n, u(s));
            } else {
                watcall(game::memset_addr, u(s->data) + n, 0, s->data_size - n, u(s));
            }
        }
        s->bytes_played = pos;
        if (block + 1 >= s->num_buffers) s->last_update = 0;
        else s->last_update = block + 1;
        watcall(game::soundContinue_addr, u(s), 0, 0, u(s));
    } else {
        dsb_set_current_position(s->dsound_buffer, pos);
    }
    return set_err(SND_ERR_OK);
}

// sound_timer_callback 0x41b017: the winmm TimerProc (uID, uMsg, dwUser, dw1, dw2; ret 0x14): calls dwUser
// (non-null) with EAX = dwUser, the other registers as winmm left them. EAX: the proc's, or the caller's.
uint32_t sound_timer_callback_(const WatcomArgs& a) {
    const uint32_t proc = a.stack[2];
    if (!proc) return a.eax;
    return watcall(proc, proc, a.edx, a.ebx, a.ecx);
}

// sound_timer_start 0x41b03b (eax = delay ms, edx = dwUser, ebx = out id): timeSetEvent(delay, 10,
// sound_timer_callback, dwUser, TIME_PERIODIC) -> *out; 0, or 0x20 when it returned 0.
uint32_t sound_timer_start_(uint32_t delay, uint32_t user, int32_t* out) {
    *out = (int32_t)iat_timeSetEvent(delay, 10, game::sound_timer_callback_addr, user, 1);
    return set_err(*out != 0 ? SND_ERR_OK : SND_ERR_DSOUND);
}

// sound_timer_stop 0x41b0a8 (eax = &id): unless -1, timeKillEvent(id) and id = -1. EAX: the pointer.
uint32_t sound_timer_stop_(int32_t* id) {
    if (*id != -1) {
        iat_timeKillEvent((uint32_t)*id);
        *id = -1;
    }
    return u(id);
}

// sound_remove_fade_entry 0x41b3e0: a fade whose sound is FADING is unlinked from snd_fade_list, its sound's
// FADING cleared, sound = 0, and pushed on the free list. Otherwise nothing. EAX: 0 (null record), the
// record, or its sound (not FADING).
uint32_t sound_remove_fade_entry_(snd_fade* f) {
    if (!f) return 0;
    if (!f->sound) return u(f);
    if (!(f->sound->status & SND_STATUS_FADING)) return u(f->sound);
    if (f->prev) f->prev->next = f->next;
    else snd_fade_list = f->next;
    if (f->next) f->next->prev = f->prev;
    *(uint8_t*)((uint8_t*)f->sound + 0x40) &= (uint8_t)~SND_STATUS_FADING;
    f->sound = 0;
    f->next = snd_fade_free_list;
    snd_fade_free_list = f;
    return u(f);
}

// sound_remove_fade 0x41b47a: a FADING sound's first fade record removed. EAX: the sound (not FADING), 0
// (none found) or sound_remove_fade_entry's.
uint32_t sound_remove_fade_(snd_sound* s) {
    if (!(s->status & SND_STATUS_FADING)) return u(s);
    for (snd_fade* f = snd_fade_list; f; f = f->next)
        if (f->sound == s) return watcall(game::sound_remove_fade_entry_addr, u(f));
    return 0;
}

// sound_fade_tick 0x41b4ca (winmm timer thread): every fade (next read first) steps current by delta and sets
// the volume (low 16 bits); one that would reach or pass target ends instead: target != 0 just removed (the
// volume isn't set to target); target 0: pause_at_end -> sound_pause, volume back to initial; else not
// AUTO_DELETE -> sound_stop, initial = current = target, delta 0, volume (word) target; else sound_delete
// (and the removal then reads the freed sound). No fades left: the timer killed. EAX: 0 or timer_stop's.
uint32_t sound_fade_tick_() {
    snd_fade* f = snd_fade_list;
    while (f) {
        snd_fade* const next = f->next;
        const int32_t stepped = (int32_t)((uint32_t)f->current + (uint32_t)f->delta);
        bool ends;
        if (f->current <= f->target && stepped >= f->target) ends = true;
        else if (f->current < f->target) ends = false;
        else ends = stepped <= f->target;
        if (ends) {
            if (f->target == 0) {
                if (f->pause_at_end) {
                    watcall(game::sound_pause_addr, u(f->sound));
                    watcall(game::sound_set_volume_addr, u(f->sound), (uint32_t)f->initial);
                } else if (!(f->sound->type & SND_TYPE_AUTO_DELETE)) {
                    watcall(game::sound_stop_addr, u(f->sound));
                    f->initial = f->target;
                    f->current = f->initial;
                    f->delta = 0;
                    watcall(game::sound_set_volume_addr, u(f->sound), (uint32_t)(uint16_t)f->target);
                } else {
                    watcall(game::sound_delete_addr, u(f->sound));
                }
            }
            watcall(game::sound_remove_fade_entry_addr, u(f));
        } else {
            f->current = (int32_t)((uint32_t)f->current + (uint32_t)f->delta);
            watcall(game::sound_set_volume_addr, u(f->sound), (uint32_t)(uint16_t)f->current);
        }
        f = next;
    }
    if (snd_fade_list == 0) return watcall(game::sound_timer_stop_addr, 0x45bd78);
    return 0;
}

// sound_internal_fade 0x41b618 (sound, duration ms, target, pause_at_end): reuses the sound's record when
// FADING, else one from the free list or snd_proc_malloc(0x20) (EDX/EBX/ECX = the arguments), pushed on
// snd_fade_list. None: 0x1f. initial = current = sound_get_volume, delta = (target - initial) * 1000 /
// (duration * 40) (signed, wrapping; duration 0 faults), FADING set, sound_play unless playing; the 40 ms
// timer started (dwUser sound_fade_tick) when snd_fade_timer is -1: its result, else 0.
uint32_t sound_internal_fade_(snd_sound* s, int32_t duration, int32_t target, int32_t pause) {
    snd_fade* f = 0;
    if (!snd_fades_ready) return set_err(SND_ERR_NOT_INIT);
    if (!s) return set_err(SND_ERR_BAD_ARG);
    if (s->status & SND_STATUS_FADING) {
        for (f = snd_fade_list; f && f->sound != s; f = f->next) {}
    }
    if (!f) {
        if (snd_fade_free_list) {
            f = snd_fade_free_list;
            snd_fade_free_list = snd_fade_free_list->next;
        } else {
            f = (snd_fade*)watcall(snd_proc_malloc, 0x20, (uint32_t)duration, (uint32_t)target, (uint32_t)pause);
        }
        if (f) {
            if (snd_fade_list) snd_fade_list->prev = f;
            f->prev = 0;
            f->next = snd_fade_list;
            snd_fade_list = f;
            f->sound = s;
        }
    }
    if (!f) return set_err(SND_ERR_NO_FADE);
    f->target = target;
    f->initial = (int32_t)watcall(game::sound_get_volume_addr, u(s));
    f->current = f->initial;
    f->pause_at_end = pause;
    const int32_t num = (int32_t)(((uint32_t)target - (uint32_t)f->initial) * 1000u);
    const int32_t den = (int32_t)((uint32_t)duration * 40u);
    f->delta = num / den;
    *(uint8_t*)((uint8_t*)s + 0x40) |= SND_STATUS_FADING;
    if (!watcall(game::sound_is_playing_addr, u(s))) watcall(game::sound_play_addr, u(s));
    if (snd_fade_timer == -1) return watcall(game::sound_timer_start_addr, 0x28, game::sound_fade_tick_addr, 0x45bd78);
    return set_err(SND_ERR_OK);
}

// sound_fade 0x41b7dd / sound_fade_and_pause 0x41b80f: sound_internal_fade with pause_at_end 0 / 1.
uint32_t sound_fade_(uint32_t s, uint32_t duration, uint32_t target) {
    return watcall(game::sound_internal_fade_addr, s, duration, target, 0);
}
uint32_t sound_fade_and_pause_(uint32_t s, uint32_t duration, uint32_t target) {
    return watcall(game::sound_internal_fade_addr, s, duration, target, 1);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(play) { return sound_play_((snd_sound*)a.eax); }
ADAPTER(stop) { return sound_stop_((snd_sound*)a.eax); }
ADAPTER(pause) { return sound_pause_((snd_sound*)a.eax); }
ADAPTER(resume) { return sound_resume_((snd_sound*)a.eax); }
ADAPTER(cont) { return soundContinue_((snd_sound*)a.eax, a.ecx); }
ADAPTER(continue_all) { return sound_continue_all_(a.ecx); }
ADAPTER(update) { return sound_update_(a.ecx); }
ADAPTER(pause_all) { (void)a; return soundPauseAll_(); }
ADAPTER(pause_fade_all) { return soundPauseFadeAll_(a.eax, a.edx); }
ADAPTER(resume_all) { (void)a; return sound_resume_all_(); }
ADAPTER(set_volume) { return sound_set_volume_((snd_sound*)a.eax, (int32_t)a.edx); }
ADAPTER(set_pan) { return sound_set_pan_((snd_sound*)a.eax, a.edx); }
ADAPTER(get_position) { return sound_get_position_((snd_sound*)a.eax); }
ADAPTER(set_position) { return sound_set_position_((snd_sound*)a.eax, a.edx); }
ADAPTER(timer_callback) { return sound_timer_callback_(a); }
ADAPTER(timer_start) { return sound_timer_start_(a.eax, a.edx, (int32_t*)a.ebx); }
ADAPTER(timer_stop) { return sound_timer_stop_((int32_t*)a.eax); }
ADAPTER(remove_fade_entry) { return sound_remove_fade_entry_((snd_fade*)a.eax); }
ADAPTER(remove_fade) { return sound_remove_fade_((snd_sound*)a.eax); }
ADAPTER(fade_tick) { (void)a; return sound_fade_tick_(); }
ADAPTER(internal_fade) { return sound_internal_fade_((snd_sound*)a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx); }
ADAPTER(fade) { return sound_fade_(a.eax, a.edx, a.ebx); }
ADAPTER(fade_and_pause) { return sound_fade_and_pause_(a.eax, a.edx, a.ebx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_sound(const WatcomArgs& a, PortRegion* r, int max) {     // the sound record
    if (!a.eax || max < 1) return 0;
    r[0] = {(void*)a.eax, sizeof(snd_sound)};
    return 1;
}
static int fp_sound_heap(const WatcomArgs& a, PortRegion* r, int max) {   // the sound record, the heap
    const int n = fp_sound(a, r, max);
    return n + heap_footprint(a, r + n, max - n);
}
static int fp_out_ebx(const WatcomArgs& a, PortRegion* r, int max) {    // the id out-pointer
    if (max < 1) return 0;
    r[0] = {(void*)a.ebx, 4};
    return 1;
}
static int fp_out_eax(const WatcomArgs& a, PortRegion* r, int max) {    // the id it clears
    if (max < 1) return 0;
    r[0] = {(void*)a.eax, 4};
    return 1;
}

// (all but the two fade-list ones call DirectSound, the timer imports or stored procs: not shadowed)
PORT_FN(sound_play, play_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stop, stop_in, 0, fp_sound, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_pause, pause_in, 0, fp_sound, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_resume, resume_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(soundContinue, cont_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_continue_all, continue_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_update, update_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(soundPauseAll, pause_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(soundPauseFadeAll, pause_fade_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_resume_all, resume_all_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_volume, set_volume_in, 0, fp_sound, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_set_pan, set_pan_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_get_position, get_position_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_position, set_position_in, 0, fp_sound_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_timer_callback, timer_callback_in, 0x14, fp_heap, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_timer_start, timer_start_in, 0, fp_out_ebx, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_timer_stop, timer_stop_in, 0, fp_out_eax, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_remove_fade_entry, remove_fade_entry_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_remove_fade, remove_fade_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_fade_tick, fade_tick_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_internal_fade, internal_fade_in, 0, fp_heap, PORT_NO_SHADOW, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(sound_fade, fade_in, 0, fp_heap, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_fade_and_pause, fade_and_pause_in, 0, fp_heap, PORT_NO_SHADOW, 0x51, 0x56, 0x57, 0x55, 0x89)
