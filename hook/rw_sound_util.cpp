// bmport -- rewrites from the sound library (sound_lib.h): the small ones. The default memory and file-I/O
// procs (thin wrappers over the C library), the setters and getters of the sound record and the library's
// globals, the error strings, the list link, the master volume, and the empty stubs left in the API.
//
// Most return snd_last_error after setting it. Several set SND_ERR_BAD_ARG (0x16) on success (user data,
// callback, channels, loop points, stub 41a81d), and the record getters/setters don't check the sound for
// null unless noted: a null sound faults, as in the original.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include "sound_lib.h"

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
inline snd_sound* S(uint32_t p) { return (snd_sound*)p; }

// ---- the default memory procs (0x45bd80..0x45bd88 start out pointing here) --------------------------------
uint32_t sound_default_malloc_(uint32_t size) { return watcall(game::malloc_addr, size); }
uint32_t sound_default_realloc_(uint32_t p, uint32_t size) { return watcall(game::realloc_addr, p, size); }
// (the result: free's EAX)
uint32_t sound_default_free_(uint32_t p) { return watcall(game::free_addr, p); }

// The three memory procs replaced as given (nulls too). EAX at the return: the free proc.
uint32_t sound_set_memory_procs_(uint32_t m, uint32_t r, uint32_t f) {
    snd_proc_malloc = m;
    snd_proc_realloc = r;
    snd_proc_free = f;
    return f;
}

// ---- the default file-I/O procs (the table at 0x45bd8c) ---------------------------------------------------
// The file's size: tell, seek to the end (the size), seek back to where it was (absolute).
uint32_t sound_default_filesize_(uint32_t fd) {
    const uint32_t pos = watcall(game::tell_addr, fd);
    const uint32_t size = watcall(game::lseek_addr, fd, 0, 2);
    watcall(game::lseek_addr, fd, pos, 0);
    return size;
}
uint32_t sound_default_tell_(uint32_t fd) { return watcall(game::tell_addr, fd); }
uint32_t sound_default_write_(uint32_t fd, uint32_t buf, uint32_t n) { return watcall(game::write_addr, fd, buf, n); }
uint32_t sound_default_read_(uint32_t fd, uint32_t buf, uint32_t n) { return watcall(game::read_addr, fd, buf, n); }
// The C library's open (cdecl, varargs) with two arguments; the word above them is the original's local copy
// of the name, so an O_CREAT mode would take the name as its permission: passed as a third word to match.
uint32_t sound_default_open_(uint32_t name, uint32_t mode) {
    const uint32_t args[3] = {name, mode, name};
    return cdecl_call(game::open_addr, 3, args);
}
uint32_t sound_default_seek_(uint32_t fd, uint32_t off, uint32_t whence) { return watcall(game::lseek_addr, fd, off, whence); }
uint32_t sound_default_close_(uint32_t fd) { return watcall(game::close_addr, fd); }
// The default table's address
uint32_t sound_get_default_file_io_() { return u(&snd_default_file_io); }
// The default name mangler: the name unchanged
uint32_t sound_default_name_mangler_(uint32_t name) { return name; }

// The message for an error code: -1 means snd_last_error; anything outside 0..0x20 (signed) gives entry 0x20.
uint32_t sound_error_string_(int32_t code) {
    if (code == -1) code = (int32_t)snd_last_error;
    if (code < 0 || code > 0x20) code = 0x20;
    return (uint32_t)snd_error_strings[code];
}

uint32_t sound_num_playing_() { return (uint32_t)snd_num_playing; }

// The status tests: 0 for a null sound or one without a buffer, else that status bit (unshifted). Error untouched.
uint32_t status_bit(uint32_t s, uint32_t bit) {
    if (!s || !S(s)->dsound_buffer) return 0;
    return S(s)->status & bit;
}

// flags & mask / type & mask; a null sound: SND_ERR_BAD_ARG set and returned (else the error is untouched).
uint32_t sound_flags_(uint32_t s, uint32_t mask) {
    if (!s) return snd_last_error = SND_ERR_BAD_ARG;
    return S(s)->flags & mask;
}
uint32_t sound_type_(uint32_t s, uint32_t mask) {
    if (!s) return snd_last_error = SND_ERR_BAD_ARG;
    return S(s)->type & mask;
}

// user_data stored (no null check); SND_ERR_BAD_ARG on success.
uint32_t sound_set_user_data_(uint32_t s, uint32_t v) {
    S(s)->user_data = v;
    return snd_last_error = SND_ERR_BAD_ARG;
}
uint32_t sound_get_user_data_(uint32_t s) { return S(s)->user_data; }

uint32_t sound_set_name_mangler_(uint32_t f) {
    snd_name_mangler = f;
    return snd_last_error = SND_ERR_OK;
}

// (eax, edx ignored) SND_ERR_BAD_ARG
uint32_t sound_stub_41a81d_() { return snd_last_error = SND_ERR_BAD_ARG; }

// callback and its data stored (no null check); SND_ERR_BAD_ARG on success.
uint32_t sound_set_callback_(uint32_t s, uint32_t cb, uint32_t data) {
    S(s)->callback = cb;
    S(s)->cb_data = data;
    return snd_last_error = SND_ERR_BAD_ARG;
}

// The format pointer is read first (no null check). Only channels == 3 (unsigned) does anything: 2 channels,
// block_align = bits * 2 / 8, avg_bytes = snd_sample_rate * block_align. SND_ERR_BAD_ARG either way.
uint32_t sound_set_channels_(uint32_t s, uint32_t channels) {
    snd_wave_format* const f = S(s)->desc.format;
    if (channels == 3) {
        f->channels = 2;
        f->block_align = (uint16_t)(((int32_t)f->bits_per_sample * 2) / 8);
        f->avg_bytes_per_sec = snd_sample_rate * f->block_align;
    }
    return snd_last_error = SND_ERR_BAD_ARG;
}

uint32_t sound_set_global_45bd7c_(uint32_t v) {
    snd_unused_45bd7c = v;
    return snd_last_error = SND_ERR_OK;
}

// Not initialized: SND_ERR_NOT_INIT; null sound: SND_ERR_BAD_ARG; else read_limit stored.
uint32_t sound_set_read_limit_(uint32_t s, uint32_t v) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    if (!s) return snd_last_error = SND_ERR_BAD_ARG;
    S(s)->read_limit = v;
    return snd_last_error = SND_ERR_OK;
}

// A sound's I/O procs: each non-null one replaces the sound's (fd untouched). Checks as set_read_limit.
uint32_t sound_set_file_io_(uint32_t s, uint32_t open, uint32_t close, uint32_t read, uint32_t write,
                            uint32_t seek, uint32_t tell, uint32_t filelength) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    if (!s) return snd_last_error = SND_ERR_BAD_ARG;
    snd_file_io& io = S(s)->io;
    if (open) io.open = open;
    if (close) io.close = close;
    if (read) io.read = read;
    if (write) io.write = write;
    if (seek) io.seek = seek;
    if (tell) io.tell = tell;
    if (filelength) io.filelength = filelength;
    return snd_last_error = SND_ERR_OK;
}

// The empty API entries: arguments ignored, SND_ERR_OK set and returned (41ae83: 0 returned, error untouched).
uint32_t sound_stub_ok_() { return snd_last_error = SND_ERR_OK; }

// Loop points in sample frames, stored in bytes (frame = channels * (bits / 8)): loops (the count, times the
// frame size unless -1: a quirk kept), loop_start = start * frame, loop_end = loop_start + length * frame or
// -1. No null check; SND_FLAG_LOOPING set; SND_ERR_BAD_ARG on success.
uint32_t sound_set_loop_points_(uint32_t s, int32_t loops, int32_t start, int32_t length) {
    snd_sound* const p = S(s);
    const snd_wave_format* const f = p->desc.format;
    const uint32_t frame = (uint32_t)f->channels * (uint32_t)((int32_t)f->bits_per_sample / 8);   // (imul: low 32 bits)
    const uint32_t first = (uint32_t)start * frame;
    p->loops = loops != -1 ? (int32_t)((uint32_t)loops * frame) : -1;
    p->loop_start = first;
    p->loop_end = length != -1 ? (int32_t)(first + (uint32_t)length * frame) : -1;
    *((uint8_t*)&p->flags) |= (uint8_t)SND_FLAG_LOOPING;
    return snd_last_error = SND_ERR_BAD_ARG;
}

// Out of 0..0x7fff (signed): SND_ERR_DSOUND. Else the master volume stored and every sound on snd_list
// re-applies its own volume (sound_set_volume, results ignored); SND_ERR_OK.
uint32_t sound_set_master_volume_(int32_t v) {
    if (v < 0 || v > 0x7fff) return snd_last_error = SND_ERR_DSOUND;
    snd_master_volume = v;
    for (snd_sound* s = snd_list; s; s = s->next) watcall(game::sound_set_volume_addr, u(s), (uint32_t)s->volume);
    return snd_last_error = SND_ERR_OK;
}

// Checks as set_read_limit; min_read_buffer = 1 when n < 1 (signed), num_buffers when n > num_buffers
// (unsigned), else n.
uint32_t sound_set_min_read_buffer_(uint32_t s, uint32_t n) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    if (!s) return snd_last_error = SND_ERR_BAD_ARG;
    snd_sound* const p = S(s);
    if ((int32_t)n < 1) p->min_read_buffer = 1;
    else if (n > p->num_buffers) p->min_read_buffer = (int32_t)p->num_buffers;
    else p->min_read_buffer = (int32_t)n;
    return snd_last_error = SND_ERR_OK;
}

// The sound pushed on the front of snd_list. EAX at the return: the sound.
uint32_t sound_link_(uint32_t s) {
    snd_sound* const p = S(s);
    p->prev = 0;
    p->next = snd_list;
    if (snd_list) snd_list->prev = p;
    snd_list = p;
    return s;
}

// The default I/O table's procs: each non-null one replaces the default (fd untouched). Not initialized:
// SND_ERR_NOT_INIT.
uint32_t sound_set_default_file_io_(uint32_t open, uint32_t close, uint32_t read, uint32_t write,
                                    uint32_t seek, uint32_t tell, uint32_t filelength) {
    if (!snd_initialized) return snd_last_error = SND_ERR_NOT_INIT;
    snd_file_io& io = snd_default_file_io;
    if (open) io.open = open;
    if (close) io.close = close;
    if (read) io.read = read;
    if (write) io.write = write;
    if (seek) io.seek = seek;
    if (tell) io.tell = tell;
    if (filelength) io.filelength = filelength;
    return snd_last_error = SND_ERR_OK;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(default_malloc) { return sound_default_malloc_(a.eax); }
ADAPTER(default_realloc) { return sound_default_realloc_(a.eax, a.edx); }
ADAPTER(default_free) { return sound_default_free_(a.eax); }
ADAPTER(set_memory_procs) { return sound_set_memory_procs_(a.eax, a.edx, a.ebx); }
ADAPTER(default_filesize) { return sound_default_filesize_(a.eax); }
ADAPTER(default_tell) { return sound_default_tell_(a.eax); }
ADAPTER(default_write) { return sound_default_write_(a.eax, a.edx, a.ebx); }
ADAPTER(default_read) { return sound_default_read_(a.eax, a.edx, a.ebx); }
ADAPTER(default_open) { return sound_default_open_(a.eax, a.edx); }
ADAPTER(default_seek) { return sound_default_seek_(a.eax, a.edx, a.ebx); }
ADAPTER(default_close) { return sound_default_close_(a.eax); }
ADAPTER(get_default_file_io) { (void)a; return sound_get_default_file_io_(); }
ADAPTER(default_name_mangler) { return sound_default_name_mangler_(a.eax); }
ADAPTER(error_string) { return sound_error_string_((int32_t)a.eax); }
ADAPTER(num_playing) { (void)a; return sound_num_playing_(); }
ADAPTER(is_playing) { return status_bit(a.eax, SND_STATUS_PLAYING); }
ADAPTER(done) { return status_bit(a.eax, SND_STATUS_DONE); }
ADAPTER(is_fading) { return status_bit(a.eax, SND_STATUS_FADING); }
ADAPTER(is_paused) { return status_bit(a.eax, SND_STATUS_PAUSED); }
ADAPTER(flags) { return sound_flags_(a.eax, a.edx); }
ADAPTER(type) { return sound_type_(a.eax, a.edx); }
ADAPTER(set_user_data) { return sound_set_user_data_(a.eax, a.edx); }
ADAPTER(get_user_data) { return sound_get_user_data_(a.eax); }
ADAPTER(set_name_mangler) { return sound_set_name_mangler_(a.eax); }
ADAPTER(stub_41a81d) { (void)a; return sound_stub_41a81d_(); }
ADAPTER(set_callback) { return sound_set_callback_(a.eax, a.edx, a.ebx); }
ADAPTER(set_channels) { return sound_set_channels_(a.eax, a.edx); }
ADAPTER(set_global_45bd7c) { return sound_set_global_45bd7c_(a.eax); }
ADAPTER(set_read_limit) { return sound_set_read_limit_(a.eax, a.edx); }
ADAPTER(set_file_io) {
    return sound_set_file_io_(a.eax, a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1], a.stack[2], a.stack[3]);
}
ADAPTER(stub_ok) { (void)a; return sound_stub_ok_(); }
ADAPTER(stub_41ae83) { (void)a; return 0; }
ADAPTER(set_loop_points) { return sound_set_loop_points_(a.eax, (int32_t)a.edx, (int32_t)a.ebx, (int32_t)a.ecx); }
ADAPTER(set_min_read_buffer) { return sound_set_min_read_buffer_(a.eax, a.edx); }
ADAPTER(link) { return sound_link_(a.eax); }
ADAPTER(set_default_file_io) {
    return sound_set_default_file_io_(a.eax, a.edx, a.ebx, a.ecx, a.stack[0], a.stack[1], a.stack[2]);
}
ADAPTER(set_master_volume) { return sound_set_master_volume_((int32_t)a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_sound(const WatcomArgs& a, PortRegion* r, int max) {      // the sound record (eax), when given
    if (!a.eax || max < 1) return 0;
    r[0] = {(void*)a.eax, sizeof(snd_sound)};
    return 1;
}
static int fp_read(const WatcomArgs& a, PortRegion* r, int max) {       // the buffer (edx, ebx bytes), the heap
    r[0] = {(void*)a.edx, a.ebx};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_channels(const WatcomArgs& a, PortRegion* r, int max) {   // the wave format, for channels 3
    if (!a.eax || a.edx != 3 || max < 1) return 0;
    r[0] = {(void*)S(a.eax)->desc.format, sizeof(snd_wave_format)};
    return 1;
}

// (the C library's file calls reach the OS through the import replay in shadow checks; sound_link and the
// master volume touch other sounds in the heap; set_master_volume's SetVolume calls are harmless twice)
PORT_FN(sound_default_malloc, default_malloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_default_realloc, default_realloc_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_default_free, default_free_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_memory_procs, set_memory_procs_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_default_filesize, default_filesize_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_default_tell, default_tell_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_default_write, default_write_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_default_read, default_read_in, 0, fp_read, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_default_open, default_open_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_default_seek, default_seek_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_default_close, default_close_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_get_default_file_io, get_default_file_io_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_default_name_mangler, default_name_mangler_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_error_string, error_string_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_num_playing, num_playing_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_is_playing, is_playing_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_done, done_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_is_fading, is_fading_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_is_paused, is_paused_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_flags, flags_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_type, type_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_set_user_data, set_user_data_in, 0, fp_sound, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_get_user_data, get_user_data_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_name_mangler, set_name_mangler_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stub_41a81d, stub_41a81d_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_set_callback, set_callback_in, 0, fp_sound, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_set_channels, set_channels_in, 0, fp_channels, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_set_global_45bd7c, set_global_45bd7c_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_read_limit, set_read_limit_in, 0, fp_sound, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_set_file_io, set_file_io_in, 0x10, fp_sound, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(sound_stub_41ad9c, stub_ok_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(sound_stub_41adcd, stub_ok_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stub_41adfc, stub_ok_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stub_41ae28, stub_ok_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stub_41ae54, stub_ok_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stub_41ae83, stub_41ae83_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_stub_41aea4, stub_ok_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_loop_points, set_loop_points_in, 0, fp_sound, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(sound_set_min_read_buffer, set_min_read_buffer_in, 0, fp_sound, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(sound_link, link_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(sound_set_default_file_io, set_default_file_io_in, 0xc, 0, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(sound_set_master_volume, set_master_volume_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
