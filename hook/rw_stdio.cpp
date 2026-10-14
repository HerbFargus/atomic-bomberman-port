// bmport -- stage 2.1d: the runtime's stdio (Watcom's FILE, buffers, fopen/fclose, fgetc/fgets/fread,
// fputc/fputs/fwrite, fseek/ftell, fflush, and printf to a stream through __prtf).
//
// The FILE layout is Watcom's and stays so (the game reads +0x0c and +0x10 itself):
//
//   +0x00 ptr  +0x04 cnt  +0x08 base  +0x0c flag  +0x10 handle  +0x14 bufsize  +0x18 ungotten  +0x19 tmpfchar
//
//   flag: 0x0001 read  0x0002 write  0x0004 unget  0x0008 the buffer is malloc'd  0x0010 EOF  0x0020 error
//         0x0040 binary  0x0080 append  0x0100 full buffering  0x0200 line  0x0400 none  0x0800 a temp file
//         0x1000 dirty (unwritten output)  0x2000 a console  0x4000 (kept across reuse)
//
// The first 20 FILEs are the static __iob (0x45ca54, 0x1a bytes each; stdout is 0x45ca6e); more come from
// malloc. Each open one is on a list of {next, FILE*} nodes (0x4a606c), closed ones on a free list
// (0x4a6064) for reuse. The iob lock is the hook pair 0x45c644/648; a stream's handle lock 0x45c634/638.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

uint32_t prtf_port(uint32_t dest, const char* fmt, const uint32_t** ap, uint32_t putc);   // rw_printf.cpp

namespace {

#pragma pack(push, 1)
struct File {
    uint8_t* ptr;
    int32_t cnt;
    uint8_t* base;
    uint32_t flag;
    uint32_t handle;
    uint32_t bufsize;
    uint8_t ungotten;
    uint8_t tmpfchar;
};
#pragma pack(pop)
static_assert(sizeof(File) == 0x1a, "Watcom's FILE");
struct Node { Node* next; File* fp; };

inline uint32_t u(const void* p) { return (uint32_t)p; }
Node*& g_open = G(Node*, 0x4a606c);
Node*& g_free = G(Node*, 0x4a6064);
File* const k_iob = (File*)0x45ca54;
File* const k_iob_end = (File*)0x45cc5c;
File* const k_stdout = (File*)0x45ca6e;
uint32_t& g_fmode = G(uint32_t, 0x45cc5d);

inline uint32_t hook(uint32_t at, uint32_t a = 0) { return watcall(G(uint32_t, at), a); }
inline void lock_iob() { hook(0x45c644); }
inline void unlock_iob() { hook(0x45c648); }
inline void lock_fd(uint32_t fd) { hook(0x45c634, fd); }
inline void unlock_fd(uint32_t fd) { hook(0x45c638, fd); }
inline uint8_t& flag_lo(File* fp) { return ((uint8_t*)&fp->flag)[0]; }
inline uint8_t& flag_hi(File* fp) { return ((uint8_t*)&fp->flag)[1]; }

// the runtime, through the game's addresses
inline uint32_t call(uint32_t addr, uint32_t a = 0, uint32_t d = 0, uint32_t b = 0, uint32_t c = 0) {
    return watcall(addr, a, d, b, c);
}
inline void set_errno(uint32_t e) { call(game::__set_errno_addr, e); }
inline uint32_t flush(File* fp) { return call(game::__flush_addr, u(fp)); }
inline void ioalloc(File* fp) { call(game::__ioalloc_addr, u(fp)); }
inline uint32_t fill_buffer(File* fp) { return call(game::__fill_buffer_addr, u(fp)); }
inline uint32_t fputc_(uint32_t c, File* fp) { return call(game::fputc_addr, c, u(fp)); }
inline uint32_t fgetc_(File* fp) { return call(game::fgetc_addr, u(fp)); }

// ---- the FILE pool -----------------------------------------------------------------------------------
File* allocfp_() {
    lock_iob();
    File* fp;
    Node* node;
    uint32_t flags;
    if ((node = g_free) != 0) {                 // a closed one, reused
        fp = node->fp;
        flags = (fp->flag & 0x4003) | 3;
        g_free = node->next;
    } else {
        for (fp = k_iob; fp < k_iob_end; fp++)  // a static one not yet used
            if (!(flag_lo(fp) & 3)) break;
        if (fp < k_iob_end) {
            node = (Node*)call(game::malloc_addr, 8);
            if (!node) goto nomem;
            flags = 3;
        } else {                                // node and FILE in one block
            node = (Node*)call(game::malloc_addr, 0x22);
            flags = 0x4003;
            if (!node) goto nomem;
            fp = (File*)(node + 1);
        }
    }
    call(game::memset_addr, u(fp), 0, 0x1a);
    fp->flag = flags;
    node->fp = fp;
    node->next = g_open;
    g_open = node;
    unlock_iob();
    return fp;
nomem:
    set_errno(5);
    unlock_iob();
    return 0;
}
void freefp_(File* fp) {
    Node** link = &g_open;
    Node* node;
    for (; (node = *link) != 0; link = &node->next)
        if (node->fp == fp) break;
    if (!node) return;
    flag_lo(fp) |= 3;
    *link = node->next;
    node->next = g_free;
    g_free = node;
}
void purgefp_() {
    while (Node* n = g_free) {
        g_free = n->next;
        call(game::free_addr, u(n));
    }
}

// ---- opening and closing -----------------------------------------------------------------------------
// the mode string to the flag bits: r w a, then + b t in either order (only the first two after the letter)
uint32_t open_flags_(const char* mode) {
    uint8_t c = (uint8_t)call(game::tolower_addr, (uint8_t)mode[0]);
    if (c != 'r' && c != 'w' && c != 'a') { set_errno(9); return 0; }
    uint32_t f = 0;
    uint8_t m1 = (uint8_t)mode[1];
    if (m1 == '+') {
        uint8_t m2 = (uint8_t)mode[2];
        f = 3;
        if (m2 == 'b' || (m2 != 't' && g_fmode == 0x200)) f = 0x43;
    } else if (m1 == 'b') {
        f = 0x40;
        if ((uint8_t)mode[2] == '+') f = 0x43;
    } else if (m1 == 't') {
        if ((uint8_t)mode[2] == '+') f = 3;     // ("t" alone: neither read nor write yet)
    } else if (g_fmode == 0x200) f = 0x40;
    if (c == 'w') f |= 2;
    else if (c == 'a') f |= 0x82;
    else f |= 1;
    return f;
}
File* doopen_(const char* name, uint8_t mode, uint32_t flags, uint32_t share, File* fp) {
    flag_lo(fp) &= 0xfc;
    fp->flag |= flags;
    uint32_t omode, perm;
    if ((uint8_t)call(game::tolower_addr, mode) == 'r') {
        omode = flags & 2 ? 2 : 0;
        perm = 0;
    } else {
        omode = (flags & 1 ? 1 : 0) + 0x21;
        omode |= flags & 0x80 ? 0x10 : 0x40;
        perm = 0x180;
    }
    omode |= flags & 0x40 ? 0x200 : 0x100;
    uint32_t st[4] = {u(name), omode, share, perm};
    fp->handle = cdecl_call(game::sopen_addr, 4, st);
    if (fp->handle == 0xffffffff) {
        call(game::__freefp_addr, u(fp));
        return 0;
    }
    fp->cnt = 0;
    fp->base = 0;
    fp->bufsize = 0;
    if (flags & 0x80) call(game::fseek_addr, u(fp), 0, 2);
    call(game::__chktty_addr, u(fp));
    return fp;
}
inline File* doopen(const char* name, uint8_t mode, uint32_t flags, uint32_t share, File* fp) {
    uint32_t st[1] = {u(fp)};
    return (File*)watcall_stack(game::__doopen_addr, 1, st, u(name), mode, flags, share);
}
File* fsopen_(const char* name, const char* mode, uint32_t share) {
    uint32_t flags = call(game::__open_flags_addr, u(mode));
    if (!flags) return 0;
    File* fp = (File*)call(game::__allocfp_addr);
    if (!fp) return 0;
    return doopen(name, (uint8_t)mode[0], flags, share, fp);
}
File* freopen_reclaim_fp_(File* fp) {
    lock_iob();
    for (Node* n = g_open; n; n = n->next)
        if (n->fp == fp) {
            if (flag_lo(fp) & 3) call(game::__doclose_addr, u(fp), 1);
            unlock_iob();
            return fp;
        }
    for (Node** link = &g_free; *link; link = &(*link)->next) {
        Node* n = *link;
        if (n->fp == fp) {
            *link = n->next;
            n->next = g_open;
            g_open = n;
            unlock_iob();
            return fp;
        }
    }
    set_errno(4);
    unlock_iob();
    return 0;
}
File* freopen_(const char* name, const char* mode, File* fp) {
    uint32_t flags = call(game::__open_flags_addr, u(mode));
    if (!flags) return 0;
    uint32_t h = fp->handle;
    lock_fd(h);
    if (G(uint32_t, 0x45c96c)) hook(0x45c96c, h);
    File* r = (File*)call(game::__freopen_reclaim_fp_addr, u(fp));
    if (r) {
        r->flag &= 0x4000;
        r = doopen(name, (uint8_t)mode[0], flags, 0, r);
    }
    unlock_fd(h);
    return r;
}
uint32_t hexdigit_(uint32_t n) { n += 0x30; if ((int32_t)n > 0x39) n += 0x27; return n; }
// "tPPPP_NN.tmp": the process id's low 16 bits and the stream's number, in hex
void mktmpfile_(char* buf, uint32_t num) {
    uint32_t pid = call(game::getpid_addr);
    buf[0] = 't';
    for (char* p = buf + 4; p != buf; p--) { *p = (char)call(game::__hexdigit_addr, pid & 0xf); pid >>= 4; }
    buf[5] = '_';
    buf[6] = (char)call(game::__hexdigit_addr, ((int32_t)num >> 4) & 0xf);
    char lo = (char)call(game::__hexdigit_addr, num & 0xf);
    memcpy(buf + 8, ".tmp", 5);
    buf[7] = lo;
}
// close the stream's file: write out what's pending, put the OS position where the reader is, close the
// handle (when asked), free the buffer, delete a temp file; the handle's slot is freed either way
uint32_t doclose_(File* fp, uint32_t close) {
    if (!fp->flag) return 0xffffffff;
    uint32_t r = 0;
    if (flag_hi(fp) & 0x10) r = flush(fp);
    lock_fd(fp->handle);
    uint32_t pos = call(game::ftell_addr, u(fp));
    if (pos != 0xffffffff) call(game::lseek_addr, fp->handle, pos, 0);
    if (close) r |= call(game::__close_addr, fp->handle);
    if (flag_lo(fp) & 8) {
        call(game::free_addr, u(fp->base));
        fp->base = 0;
    }
    if (flag_hi(fp) & 8) {
        char name[16];
        call(game::__MkTmpFile_addr, u(name), fp->tmpfchar);
        call(game::remove_addr, u(name));
    }
    unlock_fd(fp->handle);
    hook(0x45c640, fp->handle);
    return r;
}
uint32_t shutdown_stream_(File* fp, uint32_t close) {
    uint32_t r = call(game::__doclose_addr, u(fp), close);
    call(game::__freefp_addr, u(fp));
    return r;
}
uint32_t fclose_(File* fp) {
    lock_iob();
    Node* n = g_open;
    while (n && n->fp != fp) n = n->next;
    unlock_iob();
    if (!n) return 0xffffffff;
    return call(game::__shutdown_stream_addr, u(fp), 1);
}

// ---- buffers -----------------------------------------------------------------------------------------
void chktty_(File* fp) {
    if (flag_hi(fp) & 0x20) return;
    if (!call(game::isatty_addr, fp->handle)) return;
    flag_hi(fp) |= 0x20;
    if (!(flag_hi(fp) & 7)) flag_hi(fp) |= 2;   // a console without a buffering mode: line buffered
}
void ioalloc_(File* fp) {
    call(game::__chktty_addr, u(fp));
    if (!fp->bufsize) fp->bufsize = flag_hi(fp) & 2 ? 0x86 : flag_hi(fp) & 4 ? 1 : 0x1000;
    fp->base = (uint8_t*)call(game::malloc_addr, fp->bufsize);
    if (!fp->base) {                            // no memory: unbuffered, through the ungot byte
        fp->bufsize = 1;
        flag_hi(fp) = (flag_hi(fp) & 0xf8) | 4;
        fp->base = &fp->ungotten;
    } else flag_lo(fp) |= 8;
    fp->cnt = 0;
    fp->ptr = fp->base;
}
File* get_std_stream_(uint32_t n) { return n <= 3 ? k_iob + n : 0; }

uint32_t fill_buffer_(File* fp) {
    if (!fp->base) ioalloc(fp);
    if ((flag_hi(fp) & 0x20) && (flag_hi(fp) & 6)) call(game::__flushall_addr, 0x2000);   // consoles first
    fp->ptr = fp->base;
    flag_lo(fp) &= 0xfb;
    if ((fp->flag & 0x2400) == 0x2400 && fp->handle == 0) {   // unbuffered console input: a key at a time
        fp->cnt = 0;
        uint32_t c = call(game::getche_addr);
        if (c != 0xffffffff) { *fp->ptr = (uint8_t)c; fp->cnt = 1; }
    } else {
        uint32_t n = flag_hi(fp) & 4 ? 1 : fp->bufsize;
        fp->cnt = (int32_t)call(game::__qread_addr, fp->handle, u(fp->ptr), n);
    }
    if (fp->cnt <= 0) {
        if (fp->cnt == 0) flag_lo(fp) |= 0x10;
        else { fp->cnt = 0; flag_lo(fp) |= 0x20; }
    }
    return (uint32_t)fp->cnt;
}
uint32_t filbuf_(File* fp) {
    if (!fill_buffer(fp)) return 0xffffffff;
    fp->cnt--;
    return *fp->ptr++;
}

// ---- reading -----------------------------------------------------------------------------------------
// text mode: a CR is dropped (the next character is taken instead) and ^Z is the end
uint32_t fgetc_impl(File* fp) {
    lock_fd(fp->handle);
    uint32_t c;
    if (!(flag_lo(fp) & 1)) {
        set_errno(4);
        flag_lo(fp) |= 0x20;
        c = 0xffffffff;
    } else {
        c = --fp->cnt < 0 ? call(game::__filbuf_addr, u(fp)) : *fp->ptr++;
    }
    if (!(flag_lo(fp) & 0x40)) {
        if (c == '\r') c = --fp->cnt < 0 ? call(game::__filbuf_addr, u(fp)) : *fp->ptr++;
        if (c == 0x1a) { flag_lo(fp) |= 0x10; c = 0xffffffff; }
    }
    unlock_fd(fp->handle);
    return c;
}
char* fgets_(char* buf, int32_t n, File* fp) {
    lock_fd(fp->handle);
    uint32_t saved = fp->flag & 0x30;
    flag_lo(fp) &= 0xcf;
    char* p = buf;
    uint32_t c = 0;
    while (--n > 0) {
        c = fgetc_(fp);
        if (c == 0xffffffff) break;
        *p++ = (char)c;
        if ((uint8_t)c == '\n') break;
    }
    char* r = buf;
    if (c == 0xffffffff && (p == buf || (flag_lo(fp) & 0x20))) r = 0;
    else *p = 0;
    fp->flag |= saved;
    unlock_fd(fp->handle);
    return r;
}
uint32_t fread_(uint8_t* buf, uint32_t size, uint32_t n, File* fp) {
    lock_fd(fp->handle);
    if (!(flag_lo(fp) & 1)) {
        set_errno(4);
        flag_lo(fp) |= 0x20;
        unlock_fd(fp->handle);
        return 0;
    }
    uint32_t total = n * size;
    if (!total) { unlock_fd(fp->handle); return 0; }
    if (!fp->base) ioalloc(fp);
    uint32_t got = 0;
    if (flag_lo(fp) & 0x40) {
        uint32_t left = total;
        for (;;) {
            if (fp->cnt) {
                uint32_t k = (uint32_t)fp->cnt > left ? left : (uint32_t)fp->cnt;
                memcpy(buf, fp->ptr, k);
                buf += k;
                got += k;
                fp->ptr += k;
                left -= k;
                fp->cnt -= k;
            }
            if (!left) break;
            if (left >= fp->bufsize || (flag_hi(fp) & 4)) {   // straight into the caller's buffer
                fp->cnt = 0;
                fp->ptr = fp->base;
                uint32_t want = left;
                if (!(flag_hi(fp) & 4) && want > 0x200) want &= ~0x1ffu;
                uint32_t r = call(game::__qread_addr, fp->handle, u(buf), want);
                if (r == 0xffffffff) { flag_lo(fp) |= 0x20; break; }
                if (!r) { flag_lo(fp) |= 0x10; break; }
                buf += r;
                left -= r;
                got += r;
            } else if (!fill_buffer(fp)) break;
        }
    } else {
        uint8_t* end = buf + total;
        for (;;) {
            if (!fp->cnt && !fill_buffer(fp)) break;
            fp->cnt--;
            uint8_t c = *fp->ptr++;
            if (c == '\r') {
                if (!fp->cnt && !fill_buffer(fp)) break;
                fp->cnt--;
                c = *fp->ptr++;
            }
            if (c == 0x1a) { flag_lo(fp) |= 0x10; break; }
            *buf++ = c;
            got++;
            if (buf == end) break;
        }
    }
    unlock_fd(fp->handle);
    return got / size;
}
uint32_t ungetc_(uint32_t c, File* fp) {
    if (c == 0xffffffff) return c;
    lock_fd(fp->handle);
    if ((flag_hi(fp) & 0x10) || !(flag_lo(fp) & 1)) {   // pending output, or not readable
        unlock_fd(fp->handle);
        return 0xffffffff;
    }
    if (!fp->base) ioalloc(fp);
    uint8_t* at;
    if (!fp->cnt) {
        fp->ptr = fp->base + fp->bufsize - 1;
        flag_lo(fp) |= 4;
        at = fp->ptr;
        fp->cnt = 1;
    } else {
        if (fp->ptr == fp->base) { unlock_fd(fp->handle); return 0xffffffff; }
        fp->cnt++;
        fp->ptr--;
        if (*fp->ptr != c) flag_lo(fp) |= 4;     // (the byte against the whole int)
        at = fp->ptr;
    }
    *at = (uint8_t)c;
    flag_lo(fp) &= 0xef;
    unlock_fd(fp->handle);
    return (uint8_t)c;
}

// ---- writing -----------------------------------------------------------------------------------------
uint32_t flush_impl(File* fp) {
    lock_fd(fp->handle);
    uint32_t r = 0;
    if (flag_hi(fp) & 0x10) {                   // write out what's pending
        flag_hi(fp) &= 0xef;
        if ((flag_lo(fp) & 2) && fp->base) {
            uint8_t* p = fp->base;
            uint32_t left = (uint32_t)fp->cnt;
            while (left && !r) {
                uint32_t w = call(game::__qwrite_addr, fp->handle, u(p), left);
                if (w == 0xffffffff) { flag_lo(fp) |= 0x20; r = w; }
                else if (!w) { set_errno(0xc); flag_lo(fp) |= 0x20; r = 0xffffffff; }
                p += w;
                left -= w;
            }
        }
    } else if (fp->base) {                      // give back what was read ahead
        flag_lo(fp) &= 0xef;
        if (!(flag_hi(fp) & 0x20)) {
            uint32_t s = (uint32_t)fp->cnt;
            if (s) s = call(game::lseek_addr, fp->handle, 0u - s, 1);
            if (s == 0xffffffff) { flag_lo(fp) |= 0x20; r = s; }
        }
    }
    fp->ptr = fp->base;
    fp->cnt = 0;
    unlock_fd(fp->handle);
    return r;
}
// text mode: a CR goes before each LF; flushed when the buffer fills, at a line's end when line
// buffered, at once when unbuffered
uint32_t fputc_impl(uint32_t c, File* fp) {
    lock_fd(fp->handle);
    if (!(flag_lo(fp) & 2)) {
        set_errno(4);
        flag_lo(fp) |= 0x20;
        unlock_fd(fp->handle);
        return 0xffffffff;
    }
    if (!fp->base) ioalloc(fp);
    uint32_t when = 0x400;
    if (c == '\n') {
        when = 0x600;
        if (!(flag_lo(fp) & 0x40)) {
            flag_hi(fp) |= 0x10;
            *fp->ptr++ = '\r';
            if (++fp->cnt == (int32_t)fp->bufsize && flush(fp)) { unlock_fd(fp->handle); return 0xffffffff; }
        }
    }
    flag_hi(fp) |= 0x10;
    *fp->ptr++ = (uint8_t)c;
    fp->cnt++;
    if ((when & fp->flag) || fp->cnt == (int32_t)fp->bufsize) {
        if (flush(fp)) { unlock_fd(fp->handle); return 0xffffffff; }
    }
    unlock_fd(fp->handle);
    return (uint8_t)c;
}
// an unbuffered stream takes the whole string line buffered, then is flushed
uint32_t fputs_(const char* s, File* fp) {
    lock_fd(fp->handle);
    if (!fp->base) ioalloc(fp);
    bool unbuf = false;
    if (flag_hi(fp) & 4) {
        flag_hi(fp) = (flag_hi(fp) & 0xf9) | 2;
        unbuf = true;
    }
    const char* p = s;
    uint32_t r = 0;
    while (*p) {
        uint32_t c = (uint8_t)*p++;
        if (fputc_(c, fp) == 0xffffffff) { r = 0xffffffff; break; }
    }
    if (unbuf) {
        flag_hi(fp) = (flag_hi(fp) & 0xf9) | 4;
        if (!r) r = flush(fp);
    }
    if (!r) r = (uint32_t)(p - s);
    unlock_fd(fp->handle);
    return r;
}
uint32_t fwrite_(const uint8_t* buf, uint32_t size, uint32_t n, File* fp) {
    lock_fd(fp->handle);
    if (!(flag_lo(fp) & 2)) {
        set_errno(4);
        flag_lo(fp) |= 0x20;
        unlock_fd(fp->handle);
        return 0;
    }
    uint32_t total = n * size;
    if (!total) { unlock_fd(fp->handle); return 0; }
    if (!fp->base) ioalloc(fp);
    uint32_t saved = fp->flag & 0x30;
    flag_lo(fp) &= 0xcf;
    uint32_t done = 0;
    if (flag_lo(fp) & 0x40) {
        uint32_t left = total;
        do {
            uint32_t k;
            if (!fp->cnt && left >= fp->bufsize) {  // straight from the caller's buffer
                uint32_t want = left & ~0x1ffu;
                if (!want) want = left;
                k = call(game::__qwrite_addr, fp->handle, u(buf), want);
                if (k == 0xffffffff) flag_lo(fp) |= 0x20;
                else if (!k) { *(uint32_t*)(call(G(uint32_t, 0x45c630)) + 4) = 0xc; flag_lo(fp) |= 0x20; }
            } else {
                k = fp->bufsize - (uint32_t)fp->cnt;
                if (k > left) k = left;
                memcpy(fp->ptr, buf, k);
                fp->cnt += k;
                flag_hi(fp) |= 0x10;
                fp->ptr += k;
                if (fp->cnt == (int32_t)fp->bufsize || (flag_hi(fp) & 4)) flush(fp);
            }
            buf += k;
            done += k;
            left -= k;
        } while (left && !(flag_lo(fp) & 0x20));
    } else {
        bool unbuf = false;
        if (flag_hi(fp) & 4) {
            flag_hi(fp) = (flag_hi(fp) & 0xfa) | 1;
            unbuf = true;
        }
        do {
            fputc_(*buf++, fp);
            if (flag_lo(fp) & 0x30) break;
        } while (total != ++done);
        if (unbuf) {
            flag_hi(fp) = (flag_hi(fp) & 0xfa) | 4;
            flush(fp);
        }
    }
    if (flag_lo(fp) & 0x20) done = 0;
    fp->flag |= saved;
    unlock_fd(fp->handle);
    return done / size;
}
uint32_t flushall_mask_(uint32_t mask) {
    lock_iob();
    uint32_t n = 0;
    for (Node* node = g_open; node; node = node->next) {
        File* fp = node->fp;
        if (!(fp->flag & mask)) continue;
        n++;
        if (flag_hi(fp) & 0x10) flush(fp);
    }
    unlock_iob();
    return n;
}
uint32_t fflush_(File* fp) {
    if (fp) return flush(fp);
    call(game::flushall_addr);
    return 0;
}

// ---- positions ---------------------------------------------------------------------------------------
// a seek within what's buffered just moves the pointer (0); else the buffer is dropped (1)
uint32_t fseek_in_buffer_(int32_t off, File* fp) {
    flag_lo(fp) &= 0xef;
    if (off <= fp->cnt && off >= (int32_t)(fp->base - fp->ptr)) {
        fp->ptr += off;
        fp->cnt -= off;
        return 0;
    }
    fp->cnt = 0;
    fp->ptr = fp->base;
    return 1;
}
uint32_t fseek_(File* fp, int32_t off, uint32_t whence) {
    lock_fd(fp->handle);
    if (flag_lo(fp) & 6) {                      // writing (or an unget): flush, then the OS seeks
        if (flag_hi(fp) & 0x10) {
            if (flush(fp)) {
                if (whence == 0 && off < 0) set_errno(9);
                unlock_fd(fp->handle);
                return 0xffffffff;
            }
        } else {
            if (whence == 1) off -= fp->cnt;
            fp->cnt = 0;
            fp->ptr = fp->base;
        }
        flag_lo(fp) &= 0xeb;                    // (only here: the reading paths keep the unget bit)
    } else if (whence == 1) {
        int32_t cnt = fp->cnt;
        if (!call(game::__fseek_in_buffer_addr, (uint32_t)off, u(fp))) { unlock_fd(fp->handle); return 0; }
        off -= cnt;
    } else if (whence == 0) {
        int32_t at = (int32_t)(call(game::tell_addr, fp->handle) - fp->cnt);
        if (!call(game::__fseek_in_buffer_addr, (uint32_t)(off - at), u(fp))) { unlock_fd(fp->handle); return 0; }
    } else if (whence == 2) {
        flag_lo(fp) &= 0xef;
        fp->ptr = fp->base;
        fp->cnt = 0;
    } else {
        set_errno(9);
        unlock_fd(fp->handle);
        return 0xffffffff;
    }
    if (call(game::lseek_addr, fp->handle, (uint32_t)off, whence) == 0xffffffff) {
        unlock_fd(fp->handle);
        return 0xffffffff;
    }
    unlock_fd(fp->handle);
    return 0;
}
uint32_t ftell_(File* fp) {
    uint32_t pos = call(game::tell_addr, fp->handle);
    if (pos == 0xffffffff) return pos;
    lock_fd(fp->handle);
    if ((flag_lo(fp) & 0x80) && (flag_hi(fp) & 0x10)) call(game::fflush_addr, u(fp));
    if (fp->cnt) pos += flag_hi(fp) & 0x10 ? fp->cnt : -fp->cnt;
    unlock_fd(fp->handle);
    return pos;
}
uint32_t rewind_(File* fp) {
    flag_lo(fp) &= 0xcf;
    return call(game::fseek_addr, u(fp), 0, 0);
}

// ---- printf to a stream ------------------------------------------------------------------------------
uint32_t sprintf_putc_(uint32_t* specs, uint8_t c) {
    uint8_t* p = (uint8_t*)specs[0];
    specs[0] = u(p + 1);
    *p = c;
    specs[4]++;
    return u(specs);
}
uint32_t fprtf_putc_(uint32_t* specs, uint32_t c) {
    uint32_t r = fputc_(c, (File*)specs[0]);
    specs[4]++;
    return r;
}
uint32_t bprintf_putc_(uint32_t* specs, uint8_t c) {
    uint32_t* b = (uint32_t*)specs[0];          // {where, the room}
    if (specs[4] < b[1]) {
        *(uint8_t*)b[0] = c;
        b[0]++;
        specs[4]++;
    }
    return u(specs);
}
// an unbuffered stream is fully buffered while it prints, then flushed
uint32_t vfprintf_(File* fp, const char* fmt, const uint32_t** ap) {
    lock_fd(fp->handle);
    uint32_t saved = fp->flag & 0x30;
    flag_lo(fp) &= 0xcf;
    if (!fp->base) ioalloc(fp);
    bool unbuf = false;
    if (flag_hi(fp) & 4) {
        flag_hi(fp) = (flag_hi(fp) & 0xfa) | 1;
        unbuf = true;
    }
    uint32_t r = call(game::__prtf_addr, u(fp), u(fmt), u(ap), game::__fprtf_putc_addr);
    if (unbuf) {
        flag_hi(fp) = (flag_hi(fp) & 0xfa) | 4;
        flush(fp);
    }
    unlock_fd(fp->handle);
    if (flag_lo(fp) & 0x20) r = 0xffffffff;
    fp->flag |= saved;
    return r;
}
uint32_t vbprintf_(char* buf, uint32_t size, const char* fmt, const uint32_t** ap) {
    uint32_t b[2] = {u(buf), size - 1};
    uint32_t r = call(game::__prtf_addr, u(b), u(fmt), u(ap), game::__bprintf_putc_addr);
    buf[r] = 0;
    return r;
}

// ---- adapters ----------------------------------------------------------------------------------------
#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(allocfp) { (void)a; return u(allocfp_()); }
ADAPTER(freefp) { freefp_((File*)a.eax); return 0; }
ADAPTER(purgefp) { (void)a; purgefp_(); return 0; }
ADAPTER(open_flags) { return open_flags_((const char*)a.eax); }
ADAPTER(doopen) { return u(doopen_((const char*)a.eax, (uint8_t)a.edx, a.ebx, a.ecx, (File*)a.stack[0])); }
ADAPTER(fsopen) { return u(fsopen_((const char*)a.eax, (const char*)a.edx, a.ebx)); }
ADAPTER(fopen) { return u(fsopen_((const char*)a.eax, (const char*)a.edx, 0)); }   // (_fsopen with share 0)
ADAPTER(reclaim) { return u(freopen_reclaim_fp_((File*)a.eax)); }
ADAPTER(freopen) { return u(freopen_((const char*)a.eax, (const char*)a.edx, (File*)a.ebx)); }
ADAPTER(fclose) { return fclose_((File*)a.eax); }
ADAPTER(shutdown) { return shutdown_stream_((File*)a.eax, a.edx); }
ADAPTER(doclose) { return doclose_((File*)a.eax, a.edx); }
ADAPTER(hexdigit) { return hexdigit_(a.eax); }
ADAPTER(mktmpfile) { mktmpfile_((char*)a.eax, a.edx); return 0; }
ADAPTER(ioalloc) { ioalloc_((File*)a.eax); return 0; }
ADAPTER(chktty) { chktty_((File*)a.eax); return 0; }
ADAPTER(std_stream) { return u(get_std_stream_(a.eax)); }
ADAPTER(fill_buffer) { return fill_buffer_((File*)a.eax); }
ADAPTER(filbuf) { return filbuf_((File*)a.eax); }
ADAPTER(fgetc) { return fgetc_impl((File*)a.eax); }
ADAPTER(fgets) { return u(fgets_((char*)a.eax, (int32_t)a.edx, (File*)a.ebx)); }
ADAPTER(fread) { return fread_((uint8_t*)a.eax, a.edx, a.ebx, (File*)a.ecx); }
ADAPTER(ungetc) { return ungetc_(a.eax, (File*)a.edx); }
ADAPTER(flush) { return flush_impl((File*)a.eax); }
ADAPTER(fputc) { return fputc_impl(a.eax, (File*)a.edx); }
ADAPTER(fputs) { return fputs_((const char*)a.eax, (File*)a.edx); }
ADAPTER(fwrite) { return fwrite_((const uint8_t*)a.eax, a.edx, a.ebx, (File*)a.ecx); }
ADAPTER(flushall_mask) { return flushall_mask_(a.eax); }
ADAPTER(flushall) { (void)a; return call(game::__flushall_addr, 0xffffffff); }
ADAPTER(fflush) { return fflush_((File*)a.eax); }
ADAPTER(fseek_in_buffer) { return fseek_in_buffer_((int32_t)a.eax, (File*)a.edx); }
ADAPTER(fseek) { return fseek_((File*)a.eax, (int32_t)a.edx, a.ebx); }
ADAPTER(ftell) { return ftell_((File*)a.eax); }
ADAPTER(rewind) { return rewind_((File*)a.eax); }
ADAPTER(prtf) { return prtf_port(a.eax, (const char*)a.edx, (const uint32_t**)a.ebx, a.ecx); }
ADAPTER(sprintf_putc) { return sprintf_putc_((uint32_t*)a.eax, (uint8_t)a.edx); }
ADAPTER(fprtf_putc) { return fprtf_putc_((uint32_t*)a.eax, a.edx); }
ADAPTER(bprintf_putc) { return bprintf_putc_((uint32_t*)a.eax, (uint8_t)a.edx); }
ADAPTER(vfprintf) { return vfprintf_((File*)a.eax, (const char*)a.edx, (const uint32_t**)a.ebx); }
ADAPTER(fprintf) {
    const uint32_t* ap = a.stack + 2;
    return call(game::vfprintf_addr, a.stack[0], a.stack[1], u(&ap));
}
ADAPTER(printf) {
    const uint32_t* ap = a.stack + 1;
    return call(game::vfprintf_addr, u(k_stdout), a.stack[0], u(&ap));
}
ADAPTER(vbprintf) { return vbprintf_((char*)a.eax, a.edx, (const char*)a.ebx, (const uint32_t**)a.ecx); }

}  // namespace

// Footprints: the heap (FILEs, nodes and buffers live there), and what a call writes outside it
int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_heap_buf(const WatcomArgs& a, PortRegion* r, int max, void* p, uint32_t n) {
    r[0] = {p, n};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_fgets(const WatcomArgs& a, PortRegion* r, int max) { return fp_heap_buf(a, r, max, (void*)a.eax, (uint32_t)(int32_t)a.edx > 0 ? a.edx : 0); }
static int fp_fread(const WatcomArgs& a, PortRegion* r, int max) { return fp_heap_buf(a, r, max, (void*)a.eax, a.edx * a.ebx); }
static int fp_mktmp(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, 13}; return 1; }
static int fp_vbprintf(const WatcomArgs& a, PortRegion* r, int max) { return fp_heap_buf(a, r, max, (void*)a.eax, a.edx); }
uint32_t prtf_dry_run(const char* fmt, const uint32_t* ap);   // rw_printf.cpp
// __prtf: the va_list pointer, and what the callback writes: a sprintf buffer (as long as the output), a
// bounded buffer and its {where, room}, or a FILE's buffer in the heap
static int fp_prtf(const WatcomArgs& a, PortRegion* r, int max) {
    int n = 0;
    r[n++] = {(void*)a.ebx, 4};
    uint32_t len = prtf_dry_run((const char*)a.edx, *(const uint32_t**)a.ebx);
    if (a.ecx == game::__sprintf_putc_addr || a.ecx == game::__vsprintf_putc_addr) r[n++] = {(void*)a.eax, len};
    else if (a.ecx == game::__bprintf_putc_addr) {
        const uint32_t* b = (const uint32_t*)a.eax;
        r[n++] = {(void*)b, 8};
        r[n++] = {(void*)b[0], len < b[1] ? len : b[1]};
    }
    return n + heap_footprint(a, r + n, max - n);
}

// the putc callbacks change the caller's specs record (on its stack) and where it points
static int fp_sprintf_putc(const WatcomArgs& a, PortRegion* r, int) {
    const uint32_t* specs = (const uint32_t*)a.eax;
    r[0] = {(void*)a.eax, 0x24};
    r[1] = {(void*)specs[0], 1};
    return 2;
}
static int fp_bprintf_putc(const WatcomArgs& a, PortRegion* r, int) {
    const uint32_t* specs = (const uint32_t*)a.eax;
    const uint32_t* b = (const uint32_t*)specs[0];
    r[0] = {(void*)a.eax, 0x24};
    r[1] = {(void*)b, 8};
    r[2] = {(void*)b[0], 1};
    return 3;
}
static int fp_fprtf_putc(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.eax, 0x24};
    return 1 + heap_footprint(a, r + 1, max - 1);
}

PORT_FN(__allocfp, allocfp_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__freefp, freefp_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(__purgefp, purgefp_in, 0, fp_heap, PORT_VOID, 0x52, 0x8b, 0x15, 0x64, 0x60)
PORT_FN(__open_flags, open_flags_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x83)
PORT_FN(__doopen, doopen_in, 4, fp_heap, 0, 0x56, 0x89, 0xc6, 0x88, 0xd0)
PORT_FN(_fsopen, fsopen_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x89, 0xc6)
PORT_FN(fopen, fopen_in, 0, fp_heap, 0, 0x53, 0x31, 0xdb, 0xe8, 0xbf)
PORT_FN(__freopen_reclaim_fp, reclaim_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(freopen, freopen_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(fclose, fclose_in, 0, fp_heap, 0, 0x53, 0x52, 0x89, 0xc3, 0xff)
PORT_FN(__shutdown_stream, shutdown_in, 0, fp_heap, 0, 0x53, 0x89, 0xc3, 0xe8, 0x7e)
PORT_FN(__doclose, doclose_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(__hexdigit, hexdigit_in, 0, 0, 0, 0x83, 0xc0, 0x30, 0x83, 0xf8)
PORT_FN(__MkTmpFile, mktmpfile_in, 0, fp_mktmp, PORT_VOID, 0x53, 0x51, 0x56, 0x57, 0x89)
PORT_FN(__ioalloc, ioalloc_in, 0, fp_heap, PORT_VOID, 0x51, 0x52, 0x89, 0xc2, 0xe8)
PORT_FN(__chktty, chktty_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x89, 0xc2)
PORT_FN(__get_std_stream, std_stream_in, 0, 0, 0, 0x52, 0x83, 0xf8, 0x03, 0x76)
PORT_FN(__fill_buffer, fill_buffer_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(__filbuf, filbuf_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x89, 0xc2)
PORT_FN(fgetc, fgetc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(fgets, fgets_in, 0, fp_fgets, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(fread, fread_in, 0, fp_fread, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(ungetc, ungetc_in, 0, fp_heap, 0, 0x53, 0x56, 0x55, 0x89, 0xc3)
PORT_FN(__flush, flush_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(fputc, fputc_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(fputs, fputs_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(fwrite, fwrite_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(__flushall, flushall_mask_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x89, 0xc1)
// (5 bytes that fall into __flushall: a whole-function copy for a shadow check would run off its end)
PORT_FN(flushall, flushall_in, 0, fp_heap, PORT_NO_SHADOW, 0xb8, 0xff, 0xff, 0xff, 0xff)
PORT_FN(fflush, fflush_in, 0, fp_heap, 0, 0x85, 0xc0, 0x0f, 0x85, 0x89)
PORT_FN(__fseek_in_buffer, fseek_in_buffer_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x80)
PORT_FN(fseek, fseek_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x89, 0xc1)
PORT_FN(ftell, ftell_in, 0, fp_heap, 0, 0x53, 0x52, 0x89, 0xc2, 0x8b)
PORT_FN(rewind, rewind_in, 0, fp_heap, 0, 0x53, 0x52, 0x8a, 0x50, 0x0c)
PORT_FN(__prtf, prtf_in, 0, fp_prtf, 0, 0x56, 0x57, 0x06, 0x55, 0x81)
PORT_FN(__sprintf_putc, sprintf_putc_in, 0, fp_sprintf_putc, PORT_VOID, 0x53, 0x51, 0x89, 0xd3, 0x8b)
PORT_FN(__vsprintf_putc, sprintf_putc_in, 0, fp_sprintf_putc, PORT_VOID, 0x53, 0x51, 0x89, 0xd3, 0x8b)
PORT_FN(__fprtf_putc, fprtf_putc_in, 0, fp_fprtf_putc, PORT_VOID, 0x53, 0x89, 0xc3, 0x89, 0xd0)
PORT_FN(__bprintf_putc, bprintf_putc_in, 0, fp_bprintf_putc, PORT_VOID, 0x53, 0x51, 0x56, 0x89, 0xd1)
PORT_FN(vfprintf, vfprintf_in, 0, fp_prtf, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(vfprintf_thunk, vfprintf_in, 0, fp_prtf, 0, 0xe9, 0xff, 0x4e, 0x00, 0x00)
PORT_FN(fprintf, fprintf_in, 0, fp_heap, PORT_CDECL, 0x53, 0x52, 0x83, 0xec, 0x04)
PORT_FN(printf, printf_in, 0, fp_heap, PORT_CDECL, 0x53, 0x52, 0x83, 0xec, 0x04)
PORT_FN(_vbprintf, vbprintf_in, 0, fp_vbprintf, 0, 0x56, 0x83, 0xec, 0x08, 0x89)
