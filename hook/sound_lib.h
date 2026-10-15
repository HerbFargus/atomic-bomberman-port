// sound_lib.h -- shared description of BM95's sound library (0x418777-0x41bb0b): the records, the globals
// and the DirectSound calls, so every transcription of the sound_* functions uses the same names.
//
// WHAT IT IS
// A small DirectSound wrapper (the same family as the GNW sound library used in Fallout). Each sound is a
// 0x94-byte record (snd_sound) with its own secondary IDirectSoundBuffer. A sound is either a "memory"
// sound (type bit 1: the whole file is read once into one buffer, the file is closed) or a "streamed" sound
// (type bit 2: the buffer is a ring of num_buffers blocks of data_size bytes, refilled from the still-open
// file as the play cursor moves on). File access goes through a per-sound table of eight watcall procs
// (snd_file_io), copied from the default table 0x45bd8c; memory comes from three replaceable procs
// (0x45bd80 malloc / 0x45bd84 realloc / 0x45bd88 free). Every API function sets snd_last_error (0x4617a4)
// and returns it (0 = ok, see SND_ERR_*).
//
// LIFECYCLE
//  1. soundInit 0x418ff7 (eax ignored, edx = default num_buffers, ebx ignored, ecx = default data_size,
//     stack = sample rate): DirectSoundCreate -> snd_dsound, SetCooperativeLevel(game hwnd, 3), creates the
//     primary buffer (snd_primary_buffer), GetCaps, SetFormat/GetFormat on the primary buffer, then
//     sound_set_master_volume(0x7fff). Sets snd_initialized and snd_fades_ready. If creating the primary
//     buffer fails it prints the reason and calls exit(1).
//  2. sound_allocate 0x4195bc (eax = type, edx = flags): mallocs and zeroes 0x94 bytes, copies the default
//     I/O table into +0x00, mallocs a 0x12-byte WAVEFORMATEX (+0x38: PCM, mono/stereo, 8/16-bit at
//     snd_sample_rate), fills the embedded DSBUFFERDESC (+0x28), and pushes the sound on the front of
//     snd_list. No DirectSound call yet (+0x24 stays 0).
//  3. sound_load 0x41986d (eax = sound, edx = file name): name -> snd_name_mangler -> io.open(name, 0x200);
//     file_size = io.filelength. Streamed: reads min(file size, num_buffers*data_size) rounded up to whole
//     blocks; memory: reads the whole file (a short read is padded with silence, or tiled if looping).
//     Hands the bytes to sound_set_data, frees the temporary copy, then: memory sound -> io.close and
//     fd = -1; streamed -> data (+0x20) = malloc(data_size), the block-refill scratch buffer.
//     sound_set_data 0x419c66 creates the IDirectSoundBuffer (IDirectSound::CreateSoundBuffer with
//     +0x28 as the descriptor, written straight into +0x24) the first time, then sound_buffer_fill 0x419b44
//     Locks / memcpys / Unlocks (Restore + retry on DSERR_BUFFERLOST).
//  4. sound_play 0x419d88: rewinds if DONE, re-applies the volume, Play (DSBPLAY_LOOPING when the sound
//     loops), snapshots last_update from GetCurrentPosition, sets PLAYING and ++snd_num_playing.
//  5. Streaming refill is NOT on a timer: soundContinue 0x41a024 is called for every sound by
//     sound_continue_all 0x41b919 <- sound_update 0x41b961, which the game registers as a GNW ticker
//     (gnw_add_ticker, from tunes at 0x428aac) and also calls directly. soundContinue reads GetStatus;
//     while the buffer still plays it calls sound_refresh_buffers 0x418a10 for streamed sounds; once it has
//     stopped (or the END flag is set) it fires callback(cb_data, 1), then deletes an auto-delete sound
//     (type bit 4) or marks it DONE and drops PLAYING.
//  6. Fades are the only timer: sound_internal_fade 0x41b618 puts a snd_fade record on snd_fade_list and,
//     if snd_fade_timer is -1, starts timeSetEvent(40 ms, resolution 10, sound_timer_callback 0x41b017,
//     dwUser = sound_fade_tick 0x41b4ca, TIME_PERIODIC). sound_fade_tick therefore runs ON THE WINMM TIMER
//     THREAD, concurrently with the game thread; it steps every fade's volume, and at the end stops,
//     pauses or deletes the sound; when the list empties it kills its own timer (snd_fade_timer = -1).
//  7. sound_delete 0x419f92: io.close if fd != -1, then sound_delete_internal 0x41ac7a: removes any fade,
//     stops it if playing (firing callback(cb_data, 1)), Releases the buffer, frees data / wave format,
//     unlinks from snd_list and frees the record. sound_exit 0x419512: deletes every sound, stops the
//     fade timer, frees the fade free list, Releases the primary buffer and the IDirectSound.
//
// FUNCTIONS THAT CALL DIRECTSOUND (vtable calls, see the helpers at the end)
//   IDirectSound:       soundInit (SetCooperativeLevel, CreateSoundBuffer, GetCaps), sound_set_data
//                       (CreateSoundBuffer), sound_exit (Release). DirectSoundCreate is imported (soundInit).
//   IDirectSoundBuffer: soundInit (primary: SetFormat, GetFormat), sound_exit (primary: Release),
//                       sound_refresh_buffers (GetCurrentPosition, Lock, Restore, Unlock), sound_rewind
//                       (SetCurrentPosition), sound_buffer_fill (Lock, Restore, Unlock), sound_play (Play,
//                       GetCurrentPosition), sound_stop (Stop), soundContinue (GetStatus), sound_set_volume
//                       (SetVolume), sound_get_volume (GetVolume), sound_set_pan (SetPan), sound_pause
//                       (GetCurrentPosition), sound_resume (SetCurrentPosition), sound_delete_internal
//                       (Release), sound_get_position (GetCurrentPosition), sound_set_position
//                       (SetCurrentPosition). sound_load calls none itself (it goes through sound_set_data).
//   winmm:              sound_timer_start (timeSetEvent), sound_timer_stop (timeKillEvent).
//
// CALLING CONVENTIONS OF STORED PROCS (all watcall, stored as raw addresses)
//   memory procs: malloc(eax=size) -> ptr; realloc(eax=ptr, edx=size) -> ptr; free(eax=ptr).
//   file I/O procs: see snd_file_io. name mangler: (eax=name) -> name, must preserve edx (open's mode is
//   left in edx across the mangler call). sound callback +0x88: (eax=cb_data, edx=event), event
//   SND_EVENT_DONE (1) when the sound finishes / is deleted while playing, SND_EVENT_LOOPED (0x400) each
//   time a stream wraps to its loop start. timer callback dwUser: void(void) called from the timer thread.
//
// QUIRKS TO KEEP (bit-for-bit)
//   - sound_pause / sound_resume set SND_ERR_BAD_ARG for a null sound or buffer but do NOT return: they go
//     on to sound_is_playing and the vtable call.
//   - sound_set_volume stores +0x4c before its null check (null sound + initialized = write to 0x4c).
//   - sound_refresh_buffers' retry Lock after Restore sizes the lock with snd_default_data_size, not the
//     sound's data_size; and it ignores GetCurrentPosition's write cursor.
//   - sound_get_position ignores the HRESULT of GetCurrentPosition.
//   - set_user_data / set_callback / set_channels / set_loop_points return SND_ERR_BAD_ARG on success.
//   - soundInit ignores its eax and ebx arguments.
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- error codes (snd_last_error 0x4617a4, index into snd_error_strings) ----
enum : uint32_t {
    SND_ERR_OK = 0,
    SND_ERR_DSOUND_CREATE = 0x08,   // DirectSoundCreate failed (soundInit)
    SND_ERR_NOT_INIT = 0x15,        // snd_initialized == 0 (fades: snd_fades_ready == 0)
    SND_ERR_BAD_ARG = 0x16,         // null sound / no buffer. ALSO returned on SUCCESS by sound_set_user_data,
                                    // sound_set_callback, sound_set_channels, sound_set_loop_points, stub 41a81d
    SND_ERR_OPEN = 0x19,            // io.open returned -1 (sound_load)
    SND_ERR_NOT_PLAYING = 0x1b,     // sound_stop / sound_pause on a sound that isn't PLAYING
    SND_ERR_ALREADY_PAUSED = 0x1c,  // sound_pause
    SND_ERR_NOT_PAUSED = 0x1d,      // sound_resume: still playing, or not paused
    SND_ERR_NO_FADE = 0x1f,         // sound_internal_fade could not get a fade record
    SND_ERR_DSOUND = 0x20,          // a DirectSound / timer call failed; sound_set_master_volume out of range;
                                    // soundContinue on a DONE sound
};

// ---- sound type (+0x44), the eax argument of sound_allocate ----
enum : uint32_t {
    SND_TYPE_MEMORY = 0x01,       // whole file in the buffer; also adds DSBCAPS_STATIC to the descriptor.
                                  // sound_load forces this (and clears STREAMED) when STREAMED isn't set
    SND_TYPE_STREAMED = 0x02,     // ring buffer refilled from the open file
    SND_TYPE_AUTO_DELETE = 0x04,  // deleted when it finishes (soundContinue) or its fade to 0 ends
    SND_TYPE_LOOP = 0x10,         // sound_allocate only: sets SND_FLAG_LOOPING, loops = -1 (forever)
    SND_TYPE_END_BY_EOF = 0x20,   // a non-looping stream ends when a read comes back short (FLAG_EOF)
                                  // instead of when bytes_played >= file_size
};

// ---- sound flags (+0x3c). The low bits are the edx argument of sound_allocate (bit 2 is forced on) ----
enum : uint32_t {
    SND_FLAG_VOLUME = 0x002,      // (always set by sound_allocate) -> DSBCAPS_CTRLVOLUME, already in the default
    SND_FLAG_PAN = 0x004,         // -> DSBCAPS_CTRLPAN
    SND_FLAG_16BIT = 0x008,       // wave format 16 bits per sample (else 8)
    SND_FLAG_LOOPING = 0x020,     // loops (+0x50) is live; Play uses DSBPLAY_LOOPING
    SND_FLAG_FREQUENCY = 0x040,   // -> DSBCAPS_CTRLFREQUENCY
    SND_FLAG_END = 0x080,         // stream has played out: refresh does nothing, soundContinue finishes it
    SND_FLAG_STREAM_ONCE = 0x100, // set by sound_load on a non-looping stream: watch for the end
    SND_FLAG_EOF = 0x200,         // the file ran out: the ring is being padded with silence
};

// ---- status flags (+0x40) ----
enum : uint32_t {
    SND_STATUS_DONE = 0x01,       // finished (sound_done); cleared by sound_rewind
    SND_STATUS_PLAYING = 0x02,    // counted in snd_num_playing (sound_is_playing)
    SND_STATUS_FADING = 0x04,     // has a record on snd_fade_list (sound_is_fading)
    SND_STATUS_PAUSED = 0x08,     // stopped by sound_pause, play cursor in pause_pos (sound_is_paused)
};

enum : uint32_t { SND_EVENT_DONE = 1, SND_EVENT_LOOPED = 0x400 };

// ---- DirectSound constants the library passes or tests ----
enum : uint32_t {
    SND_DSBCAPS_PRIMARYBUFFER = 0x1, SND_DSBCAPS_STATIC = 0x2, SND_DSBCAPS_CTRLFREQUENCY = 0x20,
    SND_DSBCAPS_CTRLPAN = 0x40, SND_DSBCAPS_CTRLVOLUME = 0x80, SND_DSBCAPS_GETCURRENTPOSITION2 = 0x10000,
    SND_DSBCAPS_DEFAULT = 0x100e0,          // what sound_allocate writes to +0x2c before ORing
    SND_DSSCL_EXCLUSIVE = 3,                // SetCooperativeLevel level used by soundInit
    SND_DSCAPS_PRIMARYSTEREO = 0x2, SND_DSCAPS_PRIMARY16BIT = 0x8,   // DSCAPS.dwFlags (+4) tests
    SND_DSBLOCK_FROMWRITECURSOR = 1,        // sound_buffer_fill's Lock flags (offset 0)
    SND_DSBPLAY_LOOPING = 1,
    SND_DSBSTATUS_PLAYING = 1, SND_DSBSTATUS_LOOPING = 4,           // soundContinue tests status & 5
    SND_DSERR_BUFFERLOST = 0x88780096,      // Lock result that triggers Restore + one retry
    SND_DSBVOLUME_MIN = (uint32_t)-10000,   // 0xffffd8f0: sound_get_volume treats it as volume 0
};

#pragma pack(push, 1)

// The file-I/O hook table: 7 watcall procs + the open handle. The default table lives at 0x45bd8c
// (defaults 0x4188f6 open, 0x418957 close, 0x4188c6 read, 0x418896 write, 0x418927 seek, 0x41886e tell,
// 0x418821 filelength; fd starts at -1). sound_allocate copies all 8 dwords into the sound;
// sound_set_file_io 0x41aba1 overrides a sound's non-null procs (+0..+0x18); sound_set_default_file_io
// 0x41b97b does the same to the default table. Neither touches fd.
struct snd_file_io {
    uint32_t open;         // +0x00 (eax=name, edx=mode; sound_load passes 0x200) -> fd, -1 = failure
    uint32_t close;        // +0x04 (eax=fd)
    uint32_t read;         // +0x08 (eax=fd, edx=buf, ebx=bytes) -> bytes read
    uint32_t write;        // +0x0c (eax=fd, edx=buf, ebx=bytes) -> bytes written (never called by the library)
    uint32_t seek;         // +0x10 (eax=fd, edx=offset, ebx=whence; the library uses whence 0) -> position
    uint32_t tell;         // +0x14 (eax=fd) -> position
    uint32_t filelength;   // +0x18 (eax=fd) -> size (the default does tell, seek end, seek back)
    int32_t fd;            // +0x1c open handle, -1 = closed (the table slot is per-sound data, not a proc)
};
static_assert(sizeof(snd_file_io) == 0x20, "sound file-I/O table");

// The PCM format record (WAVEFORMATEX, 0x12 bytes) malloc'd by sound_allocate, owned by the sound (+0x38).
struct snd_wave_format {
    uint16_t format_tag;        // +0x00 1 = PCM
    uint16_t channels;          // +0x02 1; sound_set_channels(3) makes it 2
    uint32_t samples_per_sec;   // +0x04 snd_sample_rate at allocation
    uint32_t avg_bytes_per_sec; // +0x08 rate * block_align
    uint16_t block_align;       // +0x0c channels * bits / 8
    uint16_t bits_per_sample;   // +0x0e 8 or 16 (SND_FLAG_16BIT)
    uint16_t cb_size;           // +0x10 0
};
static_assert(sizeof(snd_wave_format) == 0x12, "WAVEFORMATEX");

// DSBUFFERDESC, embedded in the sound at +0x28 and passed by address to CreateSoundBuffer. soundInit builds
// one on its stack for the primary buffer (flags SND_DSBCAPS_PRIMARYBUFFER, no format).
struct snd_buffer_desc {
    uint32_t size;          // +0x00 always 0x14
    uint32_t flags;         // +0x04 SND_DSBCAPS_*
    uint32_t buffer_bytes;  // +0x08 set by sound_set_data (its size argument) just before creation
    uint32_t reserved;      // +0x0c 0
    snd_wave_format* format;// +0x10 -> the sound's wave format
};
static_assert(sizeof(snd_buffer_desc) == 0x14, "DSBUFFERDESC");

// The sound record: 0x94 bytes from snd_proc_malloc, zeroed, then filled by sound_allocate.
struct snd_sound {
    snd_file_io io;          // +0x00 per-sound copy of the I/O procs; io.fd (+0x1c) = the open file
    uint8_t* data;           // +0x20 streamed: data_size-byte refill scratch (malloc'd by sound_load, freed
                             //       by sound_delete_internal); 0 for memory sounds
    uint32_t dsound_buffer;  // +0x24 IDirectSoundBuffer* (raw COM pointer); 0 until sound_set_data. Most
                             //       APIs reject a sound with 0 here (SND_ERR_BAD_ARG; is_* return 0)
    snd_buffer_desc desc;    // +0x28 .. +0x3b DSBUFFERDESC (flags +0x2c, buffer_bytes +0x30, format +0x38)
    uint32_t flags;          // +0x3c SND_FLAG_* (word ops at +0x3c and byte ops at +0x3d touch 0x100/0x200)
    uint32_t status;         // +0x40 SND_STATUS_*
    uint32_t type;           // +0x44 SND_TYPE_*
    uint32_t pause_pos;      // +0x48 play cursor saved by sound_pause, given back to SetCurrentPosition
    int32_t volume;          // +0x4c 0..0x7fff (initial 0x7fff); scaled by snd_master_volume when applied
    int32_t loops;           // +0x50 loops left: -1 forever, 0 none (sound_set_loop_points stores the
                             //       count times bytes-per-sample-frame unless -1 -- a quirk to keep)
    uint32_t loop_start;     // +0x54 byte offset the stream seeks back to on a loop
    int32_t loop_end;        // +0x58 byte offset that ends the loop body, -1 = end of file
    int32_t min_read_buffer; // +0x5c refresh waits until this many blocks are free (1..num_buffers, init 1)
    uint32_t file_size;      // +0x60 io.filelength at load
    uint32_t bytes_played;   // +0x64 stream: bytes the play cursor has passed (wrapped by file_size)
    uint32_t unk_68;         // +0x68 never read or written by the library (zeroed at allocation)
    uint32_t read_limit;     // +0x6c max bytes per refill (init num_buffers * data_size)
    uint32_t last_update;    // +0x70 stream: next block index to fill
    uint32_t last_position;  // +0x74 stream: play cursor at the previous refresh
    uint32_t num_buffers;    // +0x78 ring size in blocks (init snd_default_num_buffers)
    uint32_t data_size;      // +0x7c block size in bytes (init snd_default_data_size)
    uint32_t user_data;      // +0x80 sound_set_user_data / sound_get_user_data (opaque to the library)
    uint32_t cb_data;        // +0x84 first argument of the callback
    uint32_t callback;       // +0x88 watcall (eax=cb_data, edx=SND_EVENT_*); cleared after the DONE event
    snd_sound* next;         // +0x8c snd_list link (towards older sounds)
    snd_sound* prev;         // +0x90 snd_list link (towards the head); 0 for the head
};
static_assert(sizeof(snd_sound) == 0x94, "sound record");
static_assert(offsetof(snd_sound, io.fd) == 0x1c, "sound fd");
static_assert(offsetof(snd_sound, data) == 0x20, "sound data");
static_assert(offsetof(snd_sound, dsound_buffer) == 0x24, "sound DS buffer");
static_assert(offsetof(snd_sound, desc) == 0x28, "sound descriptor");
static_assert(offsetof(snd_sound, desc.flags) == 0x2c, "sound DSBCAPS");
static_assert(offsetof(snd_sound, desc.buffer_bytes) == 0x30, "sound buffer bytes");
static_assert(offsetof(snd_sound, desc.format) == 0x38, "sound wave format");
static_assert(offsetof(snd_sound, flags) == 0x3c, "sound flags");
static_assert(offsetof(snd_sound, status) == 0x40, "sound status");
static_assert(offsetof(snd_sound, type) == 0x44, "sound type");
static_assert(offsetof(snd_sound, volume) == 0x4c, "sound volume");
static_assert(offsetof(snd_sound, loops) == 0x50, "sound loops");
static_assert(offsetof(snd_sound, min_read_buffer) == 0x5c, "sound min read buffer");
static_assert(offsetof(snd_sound, read_limit) == 0x6c, "sound read limit");
static_assert(offsetof(snd_sound, num_buffers) == 0x78, "sound num buffers");
static_assert(offsetof(snd_sound, data_size) == 0x7c, "sound data size");
static_assert(offsetof(snd_sound, callback) == 0x88, "sound callback");
static_assert(offsetof(snd_sound, next) == 0x8c, "sound next");
static_assert(offsetof(snd_sound, prev) == 0x90, "sound prev");

// A volume fade (0x20 bytes from snd_proc_malloc). Active records sit on snd_fade_list (doubly linked by
// prev/next, new ones pushed at the head); finished ones go to snd_fade_free_list (singly linked through
// next, sound = 0) and are reused; only sound_exit frees them. One record per sound: a second fade on a
// FADING sound reuses its record.
struct snd_fade {
    snd_sound* sound;        // +0x00 the faded sound (0 on the free list)
    int32_t delta;           // +0x04 volume step per 40 ms tick = (target - initial) * 1000 / (duration * 40)
    int32_t target;          // +0x08 target volume
    int32_t initial;         // +0x0c volume when the fade began (sound_get_volume); restored after a
                             //       fade-to-0-and-pause
    int32_t current;         // +0x10 current volume (passed to sound_set_volume as its low 16 bits)
    int32_t pause_at_end;    // +0x14 1 = sound_fade_and_pause (pause instead of stop at volume 0)
    snd_fade* prev;          // +0x18 towards the list head; 0 for the head
    snd_fade* next;          // +0x1c
};
static_assert(sizeof(snd_fade) == 0x20, "fade record");
static_assert(offsetof(snd_fade, next) == 0x1c, "fade next");

// soundInit's DSCAPS (0x60 bytes on its stack): only size (+0, = 0x60) and flags (+4) are used.
struct snd_dscaps {
    uint32_t size;           // +0x00 0x60
    uint32_t flags;          // +0x04 SND_DSCAPS_PRIMARYSTEREO / SND_DSCAPS_PRIMARY16BIT
    uint8_t rest[0x58];      // +0x08 not read
};
static_assert(sizeof(snd_dscaps) == 0x60, "DSCAPS");

#pragma pack(pop)

// ---- globals ----
#define snd_fade_list          G(snd_fade*, 0x45bd70)   // active fades (head), 0 = none
#define snd_fade_free_list     G(snd_fade*, 0x45bd74)   // recycled fade records (through ->next)
#define snd_fade_timer         G(int32_t, 0x45bd78)     // timeSetEvent id of the fade timer; -1 = not running (initial -1)
#define snd_unused_45bd7c      G(uint32_t, 0x45bd7c)    // set by sound_set_global_45bd7c, never read (initial 2)
#define snd_proc_malloc        G(uint32_t, 0x45bd80)    // watcall malloc(eax=size); default 0x418777
#define snd_proc_realloc       G(uint32_t, 0x45bd84)    // watcall realloc(eax=ptr, edx=size); default 0x41879f; never called here
#define snd_proc_free          G(uint32_t, 0x45bd88)    // watcall free(eax=ptr); default 0x4187cb
#define snd_default_file_io    G(snd_file_io, 0x45bd8c) // default I/O table copied into each new sound (0x45bd8c..0x45bdab)
#define snd_name_mangler       G(uint32_t, 0x45bdac)    // watcall (eax=name)->name applied before io.open; default 0x4189a0 (identity)
#define snd_error_strings      ((const char* const*)0x45bdb0) // 33 entries, index 0..0x20 (sound_error_string clamps to 0x20)
#define snd_master_volume      G(int32_t, 0x461798)     // 0..0x7fff; sound volume applied = volume * master / 0x7fff
#define snd_num_playing        G(int32_t, 0x46179c)     // sounds with SND_STATUS_PLAYING (++ in sound_play, -- in stop/finish)
#define snd_default_data_size  G(uint32_t, 0x4617a0)    // soundInit ecx: block size for new sounds (also used by the refresh's retry Lock)
#define snd_last_error         G(uint32_t, 0x4617a4)    // last SND_ERR_* (every API sets it and returns it)
#define snd_default_num_buffers G(uint32_t, 0x4617a8)   // soundInit edx: ring blocks for new sounds
#define snd_primary_buffer     G(uint32_t, 0x4617ac)    // IDirectSoundBuffer* of the primary buffer (raw COM pointer)
#define snd_sample_rate        G(uint32_t, 0x4617b0)    // soundInit stack argument: rate of every new sound's format
#define snd_fades_ready        G(uint32_t, 0x4617b4)    // set to 1 by soundInit; sound_internal_fade requires it; never cleared
#define snd_initialized        G(uint32_t, 0x4617b8)    // 1 after soundInit's DirectSound setup, 0 after sound_exit
#define snd_list               G(snd_sound*, 0x4617bc)  // most recently allocated sound; chain through ->next
#define snd_dsound             G(uint32_t, 0x4617c0)    // IDirectSound* (raw COM pointer), 0 if DirectSoundCreate failed
#define snd_game_hwnd          G(uint32_t, 0x45c4d0)    // not the library's: the game's main window, given to SetCooperativeLevel
// Read-only doubles used by sound_volume_to_directsound / sound_get_volume live at 0x459d62, 0x459d6a,
// 0x459d72, 0x459d7a, 0x459d82 (read them from the image; do not copy their values into source).

// ---- DirectSound vtable calls (raw interface pointers, __stdcall, `this` first) ----
#define SND_COM_FN(obj, off) ((*(uint32_t**)(uintptr_t)(obj))[(off) / 4])

// IDirectSound
inline uint32_t ds_release(uint32_t ds)   // +0x08 sound_exit
{ typedef uint32_t(__stdcall* F)(uint32_t); return ((F)SND_COM_FN(ds, 0x08))(ds); }
inline uint32_t ds_create_sound_buffer(uint32_t ds, uint32_t desc, uint32_t out_buffer, uint32_t outer)   // +0x0c soundInit, sound_set_data (outer = 0)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t, uint32_t); return ((F)SND_COM_FN(ds, 0x0c))(ds, desc, out_buffer, outer); }
inline uint32_t ds_get_caps(uint32_t ds, uint32_t caps)   // +0x10 soundInit (snd_dscaps)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(ds, 0x10))(ds, caps); }
inline uint32_t ds_set_cooperative_level(uint32_t ds, uint32_t hwnd, uint32_t level)   // +0x18 soundInit (snd_game_hwnd, 3)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t); return ((F)SND_COM_FN(ds, 0x18))(ds, hwnd, level); }

// IDirectSoundBuffer
inline uint32_t dsb_release(uint32_t buf)   // +0x08 sound_delete_internal, sound_exit (primary)
{ typedef uint32_t(__stdcall* F)(uint32_t); return ((F)SND_COM_FN(buf, 0x08))(buf); }
inline uint32_t dsb_get_current_position(uint32_t buf, uint32_t out_play, uint32_t out_write)   // +0x10 refresh, play, pause, get_position
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x10))(buf, out_play, out_write); }
inline uint32_t dsb_get_format(uint32_t buf, uint32_t format, uint32_t size, uint32_t out_written)   // +0x14 soundInit (primary, size 0x12)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x14))(buf, format, size, out_written); }
inline uint32_t dsb_get_volume(uint32_t buf, uint32_t out_volume)   // +0x18 sound_get_volume
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x18))(buf, out_volume); }
inline uint32_t dsb_get_status(uint32_t buf, uint32_t out_status)   // +0x24 soundContinue
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x24))(buf, out_status); }
inline uint32_t dsb_lock(uint32_t buf, uint32_t offset, uint32_t bytes, uint32_t out_ptr1, uint32_t out_bytes1,
                         uint32_t out_ptr2, uint32_t out_bytes2, uint32_t flags)   // +0x2c refresh (flags 0), buffer_fill (offset 0, flags 1)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
  return ((F)SND_COM_FN(buf, 0x2c))(buf, offset, bytes, out_ptr1, out_bytes1, out_ptr2, out_bytes2, flags); }
inline uint32_t dsb_play(uint32_t buf, uint32_t reserved1, uint32_t priority, uint32_t flags)   // +0x30 sound_play (0, 0, 0 or DSBPLAY_LOOPING)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x30))(buf, reserved1, priority, flags); }
inline uint32_t dsb_set_current_position(uint32_t buf, uint32_t position)   // +0x34 rewind (0), resume (pause_pos), set_position
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x34))(buf, position); }
inline uint32_t dsb_set_format(uint32_t buf, uint32_t format)   // +0x38 soundInit (primary)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x38))(buf, format); }
inline uint32_t dsb_set_volume(uint32_t buf, uint32_t volume)   // +0x3c sound_set_volume (hundredths of dB)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x3c))(buf, volume); }
inline uint32_t dsb_set_pan(uint32_t buf, uint32_t pan)   // +0x40 sound_set_pan (pan16 * 20000 / 0xffff - 10000)
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x40))(buf, pan); }
inline uint32_t dsb_stop(uint32_t buf)   // +0x48 sound_stop
{ typedef uint32_t(__stdcall* F)(uint32_t); return ((F)SND_COM_FN(buf, 0x48))(buf); }
inline uint32_t dsb_unlock(uint32_t buf, uint32_t ptr1, uint32_t bytes1, uint32_t ptr2, uint32_t bytes2)   // +0x4c refresh, buffer_fill
{ typedef uint32_t(__stdcall* F)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t); return ((F)SND_COM_FN(buf, 0x4c))(buf, ptr1, bytes1, ptr2, bytes2); }
inline uint32_t dsb_restore(uint32_t buf)   // +0x50 refresh, buffer_fill (after DSERR_BUFFERLOST)
{ typedef uint32_t(__stdcall* F)(uint32_t); return ((F)SND_COM_FN(buf, 0x50))(buf); }
