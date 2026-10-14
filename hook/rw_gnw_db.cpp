// bmport -- stage 2.2b: GNW's file layer ("db"): files read from a DAT archive (stored, LZSS-compressed whole,
// or LZSS in 16 KB blocks) or from a patches directory on disk, through one stream record; the patches
// directory's names kept as bits in a hash table; and the archive's directory as assoc arrays.
//
//   database (0x1b0): +0 the DAT's name, +4 its FILE, +8 the path prefix inside it, +0xc the patches
//     directory (+0x10: 1 when it's ours to free), +0x14 the directories (assoc, values 0x28: each
//     directory's files, an assoc of 16-byte entries {flags, offset, size, packed size}) with +0x3c the
//     array of those, +0x40 open streams, +0x44 ten stream records, +0x1ac the hash table (0xfff bytes)
//   stream (0x24): +0 its database, +4 flags (1 binary, 2 text, 4 a patches file; 0x10 compressed whole,
//     0x20 stored, 0x40 compressed in blocks; 8 buffered), +8 in use, +0xc the patches FILE or the size,
//     +0x10 bytes left, +0x14 start in the DAT, +0x18 position in the DAT, +0x1c buffer, +0x20 its cursor
//   0x4a39b0 ten databases; 0x45c48c the current one; 0x45c494/98/9c malloc/strdup/free (0x45c490 is set
//   to 1 before each allocation); 0x45c4a0 the hash table on; 0x45c4a4/a8/ac a progress callback every
//   0x45c4a8 bytes read
//
// The game opens no DAT (db_init(0, 0, patches)): its files come from disk, through the patches path.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
#define D(p, off) G(uint32_t, (uint32_t)(p) + (off))      // a database's or a stream's field
#define B(p, off) G(uint8_t, (uint32_t)(p) + (off))
uint32_t& cur_db() { return G(uint32_t, 0x45c48c); }
uint32_t db_alloc(uint32_t n) { G(uint32_t, 0x45c490) = 1; return watcall(G(uint32_t, 0x45c494), n); }
uint32_t db_strdup(uint32_t s) { G(uint32_t, 0x45c490) = 1; return watcall(G(uint32_t, 0x45c498), s); }
void db_release(uint32_t p) { watcall(G(uint32_t, 0x45c49c), p); }
uint32_t f_seek(uint32_t f, uint32_t off, uint32_t whence) { return watcall(game::fseek_addr, f, off, whence); }
uint32_t f_tell(uint32_t f) { return watcall(game::ftell_addr, f); }
uint32_t f_read(uint32_t buf, uint32_t size, uint32_t n, uint32_t f) { return watcall(game::fread_addr, buf, size, n, f); }
uint32_t dat(uint32_t s) { return D(D(s, 0), 4); }       // the stream's DAT FILE
void progress() { watcall(G(uint32_t, 0x45c4ac)); }
uint32_t sprintf3(char* out, uint32_t fmt, uint32_t a, uint32_t b, uint32_t c = 0) {
    const uint32_t st[5] = {u(out), fmt, a, b, c};
    return cdecl_call(game::sprintf_addr, 5, st);
}
void preload(uint32_t s) { watcall(game::gnw_db_preload_buffer_addr, s); }

// ---- databases ----------------------------------------------------------------------------------------
int32_t db_create_database_(uint32_t* out) {
    uint32_t i = 0;
    if (G(uint32_t, 0x4a39b0))
        do { i++; } while (i < 10 && G(uint32_t, 0x4a39b0 + i * 4));
    if (i >= 10) return -1;
    const uint32_t db = watcall(game::gnw_db_malloc_addr, 0x1b0);
    G(uint32_t, 0x4a39b0 + i * 4) = db;
    if (!db) return -1;
    watcall(game::memset_addr, db, 0, 0x1b0);
    *out = G(uint32_t, 0x4a39b0 + i * 4);
    return 0;
}

// The DAT: its name kept, opened, its directory tree loaded; the path prefix ("" or `path`, ending in '\')
int32_t db_init_database_(uint32_t db, uint32_t name, uint32_t path) {
    if (!db) return -1;
    if (!name) return 0;
    D(db, 0) = db_strdup(name);
    if (!D(db, 0)) return -1;
    D(db, 4) = watcall(game::fopen_addr, D(db, 0), 0x45ad6c);   // "rb"
    if (!D(db, 4)) goto no_file;
    if (watcall(game::gnw_assoc_init_addr, db + 0x14, 0, 0x28, 0)) goto no_tree;
    if (watcall(game::gnw_assoc_load_addr, D(db, 4), db + 0x14, 0)) goto no_tree;
    D(db, 0x3c) = db_alloc(D(db, 0x18) * 0x28);
    if (!D(db, 0x3c)) goto no_dirs;
    {
        // (the fifth hook is whatever the original's stack held there: never read)
        const uint32_t hooks[5] = {game::gnw_db_assoc_load_dir_entry_addr, game::gnw_db_assoc_save_dir_entry_addr, 0, 0, 0};
        int32_t i = 0;
        for (; i < (int32_t)D(db, 0x18); i++) {
            const uint32_t dir = D(db, 0x3c) + i * 0x28;
            if (watcall(game::gnw_assoc_init_addr, dir, 0, 0x10, u(hooks)) != 0 ||
                watcall(game::gnw_assoc_load_addr, D(db, 4), dir, 0) != 0) {
                // the ones before it freed (from the one before this, back to the first)
                for (int32_t k = i - 1; k >= 0; k--) watcall(game::gnw_assoc_free_addr, D(db, 0x3c) + k * 0x28);
                i = -1;                         // (short of the count: the whole load fails)
                break;
            }
        }
        if (i == (int32_t)D(db, 0x18)) {
            const char* p = (const char*)path;
            if (!p || !*p) p = (const char*)0x45ad90;                   // ".\"
            else if (*p == '\\') p++;
            const uint32_t n = (uint32_t)strlen(p);
            D(db, 8) = db_alloc(n + 2);
            if (D(db, 8)) {
                char* d = (char*)D(db, 8);
                strcpy(d, p);
                if (d[n - 1] != '\\') { d[n] = '\\'; d[n + 1] = 0; }
                return 0;
            }
        }
        db_release(D(db, 0x3c));
    }
no_dirs:
    watcall(game::gnw_assoc_free_addr, db + 0x14);
no_tree:
    watcall(game::fclose_addr, D(db, 4));
no_file:
    db_release(D(db, 0));
    D(db, 0) = 0;
    return -1;
}

void db_close_database_(uint32_t db) {
    if (!db) return;
    if (D(db, 4)) { watcall(game::fclose_addr, D(db, 4)); D(db, 4) = 0; }
    if (D(db, 0)) { db_release(D(db, 0)); D(db, 0) = 0; }
    if (D(db, 0x3c)) {
        for (int32_t i = 0; i < (int32_t)D(db, 0x18); i++) watcall(game::gnw_assoc_free_addr, D(db, 0x3c) + i * 0x28);
        db_release(D(db, 0x3c));
        D(db, 0x3c) = 0;
    }
    watcall(game::gnw_assoc_free_addr, db + 0x14);
    if (D(db, 8)) { db_release(D(db, 8)); D(db, 8) = 0; }
}

// The patches directory, ending in '\' ("" for none)
int32_t db_init_patches_(uint32_t db, const char* dir) {
    if (!db) return -1;
    if (!dir) { D(db, 0xc) = 0; return 0; }
    const uint32_t n = (uint32_t)strlen(dir);
    if (!n) { D(db, 0xc) = 0x45ad94; return 0; }
    D(db, 0xc) = db_alloc(n + 2);
    if (!D(db, 0xc)) return -1;
    char* d = (char*)D(db, 0xc);
    B(db, 0x10) = 1;
    strcpy(d, dir);
    if (d[n - 1] != '\\') { d[n] = '\\'; d[n + 1] = 0; }
    return 0;
}
void db_close_patches_(uint32_t db) {
    if (!db) return;
    if (D(db, 0xc) && B(db, 0x10) == 1) db_release(D(db, 0xc));
    D(db, 0xc) = 0x45ad94;
    B(db, 0x10) = 0;
}

uint32_t db_init_(uint32_t name, uint32_t path, uint32_t patches) {
    uint32_t db;
    if (watcall(game::gnw_db_create_database_addr, u(&db)) != 0) return 0xffffffff;
    if (watcall(game::gnw_db_init_database_addr, db, name, path) != 0 ||
        watcall(game::gnw_db_init_patches_addr, db, patches) != 0) {
        watcall(game::gnw_db_close_addr, db);
        return 0xffffffff;
    }
    if (!cur_db()) cur_db() = db;
    if (G(uint32_t, 0x45c4a0) && watcall(game::gnw_db_create_hash_table_addr, db) != 0) D(db, 0x1ac) = 0;
    return db;
}
int32_t db_total_() {
    int32_t n = 0;
    for (int i = 0; i < 10; i++) if (G(uint32_t, 0x4a39b0 + i * 4)) n++;
    return n;
}
int32_t db_close_(uint32_t db) {
    if (!db || db == 0xffffffff) return -1;
    int i = 0;
    while (G(uint32_t, 0x4a39b0 + i * 4) != db)
        if (++i >= 10) return -1;
    if (db == cur_db()) cur_db() = 0;
    watcall(game::gnw_db_close_database_addr, G(uint32_t, 0x4a39b0 + i * 4));
    watcall(game::gnw_db_close_patches_addr, G(uint32_t, 0x4a39b0 + i * 4));
    const uint32_t d = G(uint32_t, 0x4a39b0 + i * 4);
    if (D(d, 0x1ac)) watcall(game::gnw_db_free_addr, D(d, 0x1ac));
    D(d, 0x1ac) = 0;
    if (G(uint32_t, 0x4a39b0 + i * 4)) {
        db_release(G(uint32_t, 0x4a39b0 + i * 4));
        G(uint32_t, 0x4a39b0 + i * 4) = 0;
    }
    return 0;
}

// ---- the patches directory's names, as bits -------------------------------------------------------------
// The name after the last `sep`, upper-cased, hashed (each step takes the length of what's left again, so
// only about the first half of the name counts) to 15 bits
int32_t db_hash_string_to_index_(uint32_t name, uint32_t sep, uint32_t* out) {
    if (!name) return -1;
    const uint32_t copy = db_strdup(name);
    watcall(game::strupr_addr, copy);
    const uint32_t at = watcall(game::strrchr_addr, copy, sep & 0xff);
    const uint8_t* p = at ? (const uint8_t*)at + 1 : (const uint8_t*)copy;
    uint32_t h = 1;
    for (uint32_t i = 0; i < strlen((const char*)p); i++) {
        h *= *p++;
        h &= 0x7fffffff;
    }
    *out = h >> 16 & 0x7fff;
    db_release(copy);
    return 0;
}
// Bit `index` set (on == 1) or its whole byte cleared (anything else: the mask is built from 0)
int32_t db_hash_set_bit_(uint32_t db, int32_t index, uint8_t on) {
    if (!G(uint32_t, 0x45c4a0)) return -1;
    if (!D(db, 0x1ac)) return -1;
    if (index >= 0x7fff) return -1;
    uint8_t* b = (uint8_t*)(D(db, 0x1ac) + index / 8);
    const uint32_t bit = (uint32_t)(index % 8) & 31;     // (shl's count: a negative remainder's low bits)
    if (on == 1) *b = (uint8_t)(*b | 1u << bit);
    else *b = (uint8_t)(*b & (0u << bit));
    return 0;
}
int32_t db_add_hash_entry_to_database_(uint32_t db, uint32_t name, uint32_t sep) {
    if (!G(uint32_t, 0x45c4a0) || !db || !D(db, 0x1ac) || !name) return -1;
    uint32_t index;
    if (watcall(game::gnw_db_hash_string_to_index_addr, name, sep & 0xff, u(&index)) != 0) return -1;
    return (int32_t)watcall(game::gnw_db_hash_set_bit_addr, db, index, 1);
}
int32_t db_search_hash_table_(uint32_t db, uint32_t name, uint32_t sep, uint8_t* out) {
    if (!G(uint32_t, 0x45c4a0) || !D(db, 0x1ac) || !name) return -1;
    uint32_t index;
    if (watcall(game::gnw_db_hash_string_to_index_addr, name, sep & 0xff, u(&index)) != 0 || index >= 0x7fff) return -1;
    *out = (uint8_t)(G(uint8_t, D(db, 0x1ac) + (index >> 3)) >> (index & 7) & 1);
    return 0;
}
// Every file under `dir` (and its subdirectories), by name
int32_t db_build_hash_table_(uint32_t db, uint32_t dir) {
    if (!G(uint32_t, 0x45c4a0) || !db || !D(db, 0x1ac)) return -1;
    char path[0x104];
    sprintf3(path, 0x45ad64, dir, 0x45ad74);       // "%s%s", dir, "*.*"
    watcall(game::strupr_addr, u(path));
    const uint32_t d = watcall(game::opendir_addr, u(path));
    if (!d) return 0;
    uint32_t e = watcall(game::readdir_addr, d);
    if (!e) { watcall(game::closedir_addr, d); return 0; }
    do {
        const uint32_t name = e + 0x1e;
        if (B(e, 0x15) & 0x10) {
            if (watcall(game::strcmp_addr, name, 0x45ad70) != 0 && watcall(game::strcmp_addr, name, 0x45ad8c) != 0) {
                sprintf3(path, 0x45ad98, dir, name, '\\');   // "%s%s%c"
                watcall(game::gnw_db_build_hash_table_addr, db, u(path));
            }
        } else watcall(game::gnw_db_add_hash_entry_to_database_addr, db, name, '\\');
        e = watcall(game::readdir_addr, d);
    } while (e);
    watcall(game::closedir_addr, d);
    return 0;
}
// A cleared table, filled from the patches directory. (A database without a table: one is made, and -1
// returned with nothing built -- or, made of no memory, cleared at address 0. Kept.)
int32_t db_reset_hash_table_(uint32_t db) {
    if (!G(uint32_t, 0x45c4a0) || !db || !D(db, 0xc)) return -1;
    if (!D(db, 0x1ac)) {
        D(db, 0x1ac) = db_alloc(0xfff);
        if (D(db, 0x1ac)) return -1;
    }
    watcall(game::memset_addr, D(db, 0x1ac), 0, 0xfff);
    return (int32_t)watcall(game::gnw_db_build_hash_table_addr, db, D(db, 0xc));
}
int32_t db_create_hash_table_(uint32_t db) {
    if (!G(uint32_t, 0x45c4a0) || !db) return -1;
    D(db, 0x1ac) = db_alloc(0xfff);
    if (!D(db, 0x1ac)) return -1;
    return (int32_t)watcall(game::gnw_db_reset_hash_table_addr, db);
}

// ---- the DAT's directory ------------------------------------------------------------------------------
// "dir\file" (an upper-case path; a leading "." or ".\" skipped) to its 16-byte entry
int32_t db_find_dir_entry_(char* name, uint32_t* entry) {
    if (!D(cur_db(), 0) || !name || !entry) return -1;
    if (*name == '.') {
        name++;
        if (*name == '\\') name++;
    }
    int32_t slash = (int32_t)strlen(name) - 1;
    while (slash >= 0 && name[slash] != '\\') slash--;
    int32_t dir = 0;
    if (slash >= 0) {
        name[slash] = 0;
        dir = (int32_t)watcall(game::gnw_assoc_search_addr, cur_db() + 0x14, u(name));
    }
    if (dir != -1) {
        const uint32_t files = D(cur_db(), 0x3c) + (uint32_t)dir * 0x28;
        const int32_t at = (int32_t)watcall(game::gnw_assoc_search_addr, files, u(name + slash + 1));
        if (at != -1) {
            if (slash >= 0) name[slash] = '\\';
            memcpy(entry, (void*)D(D(D(cur_db(), 0x3c) + (uint32_t)dir * 0x28, 0x24) + at * 8, 4), 16);
            return 0;
        }
    }
    if (slash >= 0) name[slash] = '\\';
    return -1;
}

// ---- streams ------------------------------------------------------------------------------------------
int32_t db_find_empty_position_(uint32_t* out) {
    const uint32_t db = cur_db();
    int32_t r = -1;
    if (out && (int32_t)D(db, 0x40) < 10)
        for (uint32_t i = 0; i < 10; i++)
            if (B(db, 0x4c + i * 0x24) == 0) { *out = i; r = 0; break; }
    cur_db() = db;
    return r;
}
uint32_t db_add_fp_rec_(uint32_t f, uint32_t buf, uint32_t size, uint32_t flags) {
    uint32_t s = 0, i;
    if ((int32_t)D(cur_db(), 0x40) >= 10) return 0;
    if (watcall(game::gnw_db_find_empty_position_addr, u(&i)) != 0) return 0;
    watcall(game::memset_addr, cur_db() + 0x44 + i * 0x24, 0, 0x24);
    const uint32_t db = cur_db();
    const uint32_t rec = db + 0x44 + i * 0x24;
    D(rec, 0) = db;
    if (flags & 4) {
        D(rec, 0xc) = f;
        s = rec;
    } else {
        D(rec, 0xc) = size;
        D(rec, 0x10) = size;
        switch (flags & 0xf0) {
        case 0x10:
            D(rec, 0x1c) = buf;
            D(rec, 0x20) = buf;
            s = rec;
            break;
        case 0x20:
            D(cur_db() + 0x44 + i * 0x24, 0x14) = f_tell(f);
            D(cur_db() + 0x44 + i * 0x24, 0x18) = f_tell(f);
            s = cur_db() + 0x44 + i * 0x24;
            break;
        case 0x40:
            D(cur_db() + 0x44 + i * 0x24, 0x14) = f_tell(f);
            D(cur_db() + 0x44 + i * 0x24, 0x18) = f_tell(f);
            D(cur_db() + 0x44 + i * 0x24, 0x1c) = buf;
            D(cur_db() + 0x44 + i * 0x24, 0x20) = buf + 0x4000;
            s = cur_db() + 0x44 + i * 0x24;
            break;
        }
    }
    if (s) {
        D(cur_db() + 0x44 + i * 0x24, 4) = flags;
        B(cur_db() + 0x44 + i * 0x24, 8) = 1;
        D(cur_db(), 0x40)++;
    }
    return s;
}

// Open from the patches directory (when the hash table, if on, says the name's there; always for
// writing), else from the DAT (reading only); 0 if neither. '@' first: the name as it is, no prefix.
uint32_t db_fopen_(uint32_t name, const char* mode) {
    if (!cur_db() || !name || !mode || (int32_t)D(cur_db(), 0x40) >= 10) return 0;
    int32_t write = -1;
    uint32_t text = 1;
    for (const char* m = mode; *m; m++)
        switch (*m) {
        case 'b': text = 0; break;
        case 'r': write = 1; break;           // (1: reading)
        case 'w': case 'a': case '+': write = 0; break;
        }
    if (write == -1) return 0;
    uint32_t flags = (text == 1) + 1;          // 2 text, 1 binary
    char path[0x104];
    uint32_t prefix = 1;
    if (*(const char*)name == '@') {
        strcpy(path, (const char*)name + 1);
        prefix = 0;
    }
    if (D(cur_db(), 0xc)) {
        uint8_t there = 0;
        uint32_t try_disk = 0, f = 0;
        if (prefix) sprintf3(path, 0x45ad64, D(cur_db(), 0xc), name);
        if (write == 0) {
            watcall(game::gnw_db_add_hash_entry_to_database_addr, cur_db(), name, '\\');
            try_disk = 1;
        } else if (watcall(game::gnw_db_search_hash_table_addr, cur_db(), name, '\\', u(&there)) != 0 || there == 1)
            try_disk = 1;
        if (try_disk) f = watcall(game::fopen_addr, u(path), u(mode));
        if (f) return watcall(game::gnw_db_add_fp_rec_addr, f, 0, 0, flags | 4);
    }
    if (write == 0 || !D(cur_db(), 0)) return 0;
    if (prefix) sprintf3(path, 0x45ad64, D(cur_db(), 8), name);
    uint32_t entry[4];
    watcall(game::strupr_addr, u(path), u(entry));
    if (watcall(game::gnw_db_find_dir_entry_addr, u(path), u(entry)) == 0xffffffff) return 0;
    const uint32_t f = D(cur_db(), 4);
    if (!f) return 0;
    if (f_seek(f, entry[1], 0) != 0) return 0;
    if (entry[0] == 0) entry[0] = 0x10;
    switch (entry[0] & 0xf0) {
    case 0x10: {
        const uint32_t buf = db_alloc(entry[2]);
        if (!buf) return 0;
        watcall(game::gnw_lzss_decode_to_buf_addr, D(cur_db(), 4), buf, entry[3]);
        return watcall(game::gnw_db_add_fp_rec_addr, 0, buf, entry[2], flags | 0x18);
    }
    case 0x20:
        return watcall(game::gnw_db_add_fp_rec_addr, D(cur_db(), 4), 0, entry[2], flags | 0x28);
    case 0x40: {
        const uint32_t buf = db_alloc(0x4000);
        if (!buf) return 0;
        return watcall(game::gnw_db_add_fp_rec_addr, D(cur_db(), 4), buf, entry[2], flags | 0x48);
    }
    }
    return 0;
}
// From open flags: 1 write, 0x10 append (else read); 0x100 text, 0x200 binary. -1 for none.
uint32_t db_fopen_flags_(uint32_t name, uint32_t flags) {
    char mode[4] = {0};
    watcall(game::memset_addr, u(mode), 0, 4);
    mode[0] = flags & 1 ? 'w' : flags & 0x10 ? 'a' : 'r';
    if (flags & 0x100) mode[1] = 't';
    else if (flags & 0x200) mode[1] = 'b';
    const uint32_t s = watcall(game::gnw_db_fopen_addr, name, u(mode));
    return s ? s : 0xffffffff;
}

int32_t db_fclose_(uint32_t s) {
    if (!s) return -1;
    if (D(s, 4) & 4) watcall(game::fclose_addr, D(s, 0xc));
    else {
        const uint32_t kind = D(s, 4) & 0xf0;
        if ((kind == 0x10 || kind == 0x40) && D(s, 0x1c)) db_release(D(s, 0x1c));
    }
    D(D(s, 0), 0x40)--;
    watcall(game::memset_addr, s, 0, 0x24);
    return 0;
}

// The next 16 KB block of a block-compressed stream, once its cursor has used up the last one
void db_preload_buffer_(uint32_t s) {
    if (!(D(s, 4) & 8) || (D(s, 4) & 0xf0) != 0x40 || D(s, 0x10) == 0) return;
    if (D(s, 0x1c) + 0x4000 > D(s, 0x20)) return;
    if (f_seek(dat(s), D(s, 0x18), 0) != 0) return;
    uint16_t head;
    if (watcall(game::gnw_db_fread_short_raw_addr, dat(s), u(&head)) != 0) return;
    if (head & 0x8000) f_read(D(s, 0x1c), 1, head & 0x7fff, dat(s));     // stored
    else watcall(game::gnw_lzss_decode_to_buf_addr, dat(s), D(s, 0x1c), head);
    D(s, 0x20) = D(s, 0x1c);
    D(s, 0x18) = f_tell(dat(s));
}

// The DAT stream's getc, as Watcom's macro has it: from the FILE's buffer unless it's empty, flagged, or the
// next byte is '\r' or ^Z (those through fgetc)
uint32_t dat_getc(uint32_t f) {
    if ((int32_t)D(f, 4) > 0 && !(B(f, 0xc) & 4) && *(uint8_t*)D(f, 0) != 0xd && *(uint8_t*)D(f, 0) != 0x1a) {
        D(f, 4)--;
        return *(uint8_t*)D(f, 0)++;
    }
    return watcall(game::fgetc_addr, f);
}

uint32_t db_fgetc_(uint32_t s) {
    uint32_t c = 0xffffffff;
    if (!s) goto done;
    if (D(s, 4) & 4) { c = watcall(game::fgetc_addr, D(s, 0xc)); goto done; }
    switch (D(s, 4) & 0xf0) {
    case 0x40:
        preload(s);
        // fall through
    case 0x10: {
        if (D(s, 0x10) == 0) break;
        c = *(uint8_t*)D(s, 0x20)++;
        if (--D(s, 0x10) == 0 || !(D(s, 4) & 2) || c != 0xd) break;
        if (*(uint8_t*)D(s, 0x20) != 0xa) break;
        D(s, 0x20)++;
        c = 0xa;
        D(s, 0x10)--;
        break;
    }
    case 0x20: {
        if (D(s, 0x10) == 0) break;
        if (f_seek(dat(s), D(s, 0x18), 0) != 0) break;
        c = dat_getc(dat(s));
        if (--D(s, 0x10) != 0 && (D(s, 4) & 2) && c == 0xd) {
            const uint32_t next = dat_getc(dat(s));
            if (next == 0xa) { D(s, 0x10)--; c = next; }
            else watcall(game::ungetc_addr, next, dat(s));
        }
        D(s, 0x18) = f_tell(dat(s));
        break;
    }
    }
done:
    if (G(uint32_t, 0x45c4ac) && ++G(uint32_t, 0x45c4a4) >= G(uint32_t, 0x45c4a8)) {
        G(uint32_t, 0x45c4a4) = 0;
        progress();
    }
    return c;
}

uint32_t db_fgets_(char* buf, uint32_t n, uint32_t s) {
    if (!s) return 0;
    if (D(s, 4) & 4) return watcall(game::fgets_addr, u(buf), n, D(s, 0xc));
    if (!buf) return 0;
    char* p = buf;
    uint32_t i = 0;
    while (i < n - 1) {
        const uint32_t c = watcall(game::gnw_db_fgetc_addr, s);
        if (c == 0xffffffff) break;
        *p = (char)c;
        i++;
        if (c == 0xa) break;
        p++;
    }
    buf[i] = 0;
    return i ? u(buf) : 0;
}

uint32_t db_ftell_(uint32_t s) {
    if (!s) return 0xffffffff;
    if (D(s, 4) & 4) return f_tell(D(s, 0xc));
    switch (D(s, 4) & 0xf0) {
    case 0x10: case 0x20: case 0x40: return D(s, 0xc) - D(s, 0x10);
    }
    return 0xffffffff;
}
void db_rewind_(uint32_t s) {
    if (!s) return;
    if (D(s, 4) & 4) { watcall(game::rewind_addr, D(s, 0xc)); return; }
    switch (D(s, 4) & 0xf0) {
    case 0x10:
        D(s, 0x10) = D(s, 0xc);
        D(s, 0x20) = D(s, 0x1c);
        break;
    case 0x20:
        D(s, 0x18) = D(s, 0x14);
        D(s, 0x10) = D(s, 0xc);
        break;
    case 0x40:
        D(s, 0x10) = D(s, 0xc);
        D(s, 0x20) = D(s, 0x1c) + 0x4000;
        D(s, 0x18) = D(s, 0x14);
        preload(s);
        break;
    }
}

int32_t db_fseek_(uint32_t s, int32_t off, uint32_t whence) {
    if (!s) return -1;
    if (D(s, 4) & 4) return (int32_t)f_seek(D(s, 0xc), (uint32_t)off, whence);
    const int32_t now = (int32_t)watcall(game::gnw_db_ftell_addr, s);
    int32_t pos;
    switch (whence) {
    case 0: pos = off; break;
    case 1: pos = off + now; break;
    case 2: pos = off + (int32_t)D(s, 0xc); break;
    default: pos = -1;
    }
    if (pos < 0 || (uint32_t)pos > D(s, 0xc)) return -1;
    switch (D(s, 4) & 0xf0) {
    case 0x10:
        D(s, 0x20) = D(s, 0x1c) + pos;
        break;
    case 0x20:
        if (f_seek(dat(s), D(s, 0x14) + pos, 0) != 0) return -1;
        D(s, 0x18) = f_tell(dat(s));
        break;
    case 0x40: {
        const uint32_t at = (uint32_t)(pos - now) + D(s, 0x20);
        if (at >= D(s, 0x1c) && at < D(s, 0x1c) + 0x4000) { D(s, 0x20) = at; break; }
        int32_t ahead;
        if (pos < now) {
            watcall(game::gnw_db_rewind_addr, s);
            ahead = pos;
        } else {
            D(s, 0x10) -= D(s, 0x1c) + 0x4000 - D(s, 0x20);
            D(s, 0x20) = D(s, 0x1c) + 0x4000;
            preload(s);
            ahead = pos - (int32_t)watcall(game::gnw_db_ftell_addr, s);
        }
        for (int32_t blocks = ahead / 0x4000; blocks; blocks--) {
            D(s, 0x20) = D(s, 0x1c) + 0x4000;
            D(s, 0x10) -= 0x4000;
            preload(s);
        }
        const int32_t rest = pos % 0x4000;
        if (rest) {
            D(s, 0x10) -= (uint32_t)rest;
            D(s, 0x20) += (uint32_t)rest;
        }
        break;
    }
    default:
        return -1;
    }
    D(s, 0x10) = D(s, 0xc) - (uint32_t)pos;
    return 0;
}

// fread: `count` items of `size` (from a buffer, the DAT or the file on disk), the progress callback every
// 0x45c4a8 bytes. Kept as the original has them: a stored file with a callback reads count*size whatever
// is left, and counts the items it had already allowed for on top of the bytes it read; the seek failing
// returns that allowance.
uint32_t db_fread_(uint8_t* buf, uint32_t size, uint32_t count, uint32_t s) {
    uint32_t& done = G(uint32_t, 0x45c4a4);
    const uint32_t every = G(uint32_t, 0x45c4a8);
    if (!s) return 0;
    if (D(s, 4) & 4) {
        if (!G(uint32_t, 0x45c4ac)) return f_read(u(buf), size, count, D(s, 0xc));
        uint32_t got = 0;
        int32_t left = (int32_t)(size * count);
        uint32_t chunk = G(uint32_t, 0x45c4a8) - done;
        while (left >= (int32_t)chunk) {
            const uint32_t n = f_read(u(buf), 1, chunk, D(s, 0xc));
            got += n;
            buf += n;
            left -= (int32_t)n;
            done = 0;
            progress();
            chunk = G(uint32_t, 0x45c4a8);
        }
        if (left) {
            got += f_read(u(buf), 1, (uint32_t)left, D(s, 0xc));
            done += (uint32_t)left;
        }
        return got / size;
    }
    (void)every;
    if (!buf) return 0;
    const uint32_t kind = D(s, 4) & 0xf0;
    if (kind != 0x10 && kind != 0x20 && kind != 0x40) return 0;
    if (D(s, 0x10) == 0) return 0;
    uint32_t items = D(s, 0x10) / size;
    if (items > count) items = count;
    if (!items) return 0;
    if (kind == 0x10) {
        uint32_t bytes = items * size;
        if (G(uint32_t, 0x45c4ac)) {
            uint32_t chunk = G(uint32_t, 0x45c4a8) - done;
            while (chunk <= bytes) {
                memcpy(buf, (void*)D(s, 0x20), chunk);
                buf += chunk;
                done = 0;
                D(s, 0x20) += chunk;
                D(s, 0x10) -= chunk;
                bytes -= chunk;
                progress();
                chunk = G(uint32_t, 0x45c4a8);
            }
            if (!bytes) return items;
            memcpy(buf, (void*)D(s, 0x20), bytes);
            D(s, 0x20) += bytes;
            done += bytes;
            D(s, 0x10) -= bytes;
            return items;
        }
        memcpy(buf, (void*)D(s, 0x20), bytes);
        D(s, 0x20) += bytes;
        D(s, 0x10) -= bytes;
        return items;
    }
    if (kind == 0x20) {
        if (f_seek(dat(s), D(s, 0x18), 0) != 0) return items;
        if (G(uint32_t, 0x45c4ac)) {
            uint32_t got = items;
            int32_t left = (int32_t)(count * size);
            int32_t chunk = (int32_t)(G(uint32_t, 0x45c4a8) - done);
            while (left >= chunk) {
                const uint32_t n = f_read(u(buf), 1, (uint32_t)chunk, dat(s));
                buf += n;
                done = 0;
                left -= (int32_t)n;
                got += n;
                progress();
                chunk = (int32_t)G(uint32_t, 0x45c4a8);
            }
            if (left) {
                got += f_read(u(buf), 1, (uint32_t)left, dat(s));
                done += (uint32_t)left;
            }
            D(s, 0x18) = f_tell(dat(s));
            D(s, 0x10) -= got * size;
            return got / size;
        }
        const uint32_t n = f_read(u(buf), size, items, dat(s));
        D(s, 0x18) = f_tell(dat(s));
        D(s, 0x10) -= n * size;
        return n;
    }
    // block-compressed: through the 16 KB buffer, a block at a time
    uint32_t bytes = items * size;
    auto take = [&](uint32_t want) {
        preload(s);
        const uint32_t avail = D(s, 0x1c) + 0x4000 - D(s, 0x20);
        return want < avail ? want : avail;
    };
    if (G(uint32_t, 0x45c4ac)) {
        while (bytes >= G(uint32_t, 0x45c4a8) - done) {
            const uint32_t n = take(G(uint32_t, 0x45c4a8) - done);
            memcpy(buf, (void*)D(s, 0x20), n);
            D(s, 0x20) += n;
            buf += n;
            bytes -= n;
            D(s, 0x10) -= n;
            done += n;
            if (done >= G(uint32_t, 0x45c4a8)) {
                done = 0;
                progress();
            }
        }
        while (bytes) {
            const uint32_t n = take(bytes);
            memcpy(buf, (void*)D(s, 0x20), n);
            D(s, 0x20) += n;
            buf += n;
            done += n;
            bytes -= n;
            D(s, 0x10) -= n;
        }
        return items;
    }
    while (bytes) {
        const uint32_t n = take(bytes);
        memcpy(buf, (void*)D(s, 0x20), n);
        D(s, 0x20) += n;
        buf += n;
        D(s, 0x10) -= n;
        bytes -= n;
    }
    return items;
}
uint32_t db_read_(uint32_t s, uint32_t buf, uint32_t n) { return watcall(game::gnw_db_fread_addr, buf, 1, n, s); }

// ---- typed reads and writes (big-endian) --------------------------------------------------------------
uint32_t db_fputc_(uint32_t c, uint32_t s) {
    if (s && (D(s, 4) & 4)) return watcall(game::fputc_addr, c, D(s, 0xc));
    return 0xffffffff;
}
int32_t db_fread_short_(uint32_t s, uint16_t* out) {
    const uint32_t a = watcall(game::gnw_db_fgetc_addr, s);
    if (a == 0xffffffff) return -1;
    *out = (uint8_t)a;
    const uint32_t b = watcall(game::gnw_db_fgetc_addr, s);
    if (b == 0xffffffff) return -1;
    *out = (uint16_t)((uint8_t)a << 8);
    *out = (uint16_t)((uint8_t)a << 8 | (uint8_t)b);
    return 0;
}
int32_t db_fread_int_(uint32_t s, uint32_t* out) {
    uint16_t w;
    if (watcall(game::gnw_db_fread_short_addr, s, u(&w)) == 0xffffffff) return -1;
    *out = w;
    if (watcall(game::gnw_db_fread_short_addr, s, u(&w)) == 0xffffffff) return -1;
    *out <<= 16;
    *out |= w;
    return 0;
}
int32_t db_fwrite_byte_(uint32_t s, uint8_t b) {
    uint32_t r = 0xffffffff;
    if (s && (D(s, 4) & 4)) r = watcall(game::fputc_addr, b, D(s, 0xc));
    return r != 0xffffffff ? 0 : -1;
}
int32_t db_fwrite_short_(uint32_t s, uint16_t v) {
    if (watcall(game::gnw_db_fputc_addr, (uint32_t)(v >> 8), s) == 0xffffffff) return -1;
    return watcall(game::gnw_db_fputc_addr, (uint8_t)v, s) != 0xffffffff ? 0 : -1;
}
uint32_t db_fwrite_long_(uint32_t s, uint32_t v) {
    uint32_t r = watcall(game::gnw_db_fwrite_byte_addr, s, v >> 24);
    if (r != 0xffffffff) r = watcall(game::gnw_db_fwrite_byte_addr, s, v >> 16 & 0xff);
    if (r == 0xffffffff) return r;
    r = watcall(game::gnw_db_fwrite_byte_addr, s, v >> 8 & 0xff);
    if (r == 0xffffffff) return r;
    return watcall(game::gnw_db_fwrite_byte_addr, s, v & 0xff);
}
int32_t read_raw(uint32_t f, uint32_t* out, int bytes) {
    uint32_t v = watcall(game::fgetc_addr, f);
    if (v == 0xffffffff) return -1;
    for (int k = 1; k < bytes; k++) {
        const uint32_t c = watcall(game::fgetc_addr, f);
        if (c == 0xffffffff) return -1;
        v = v << 8 | (c & 0xff);
    }
    *out = v;
    return 0;
}
int32_t db_fread_long_raw_(uint32_t f, uint32_t* out) { return read_raw(f, out, 4); }
int32_t db_fread_short_raw_(uint32_t f, uint16_t* out) {
    uint32_t v;
    if (read_raw(f, &v, 2) != 0) return -1;
    *out = (uint16_t)v;
    return 0;
}
int32_t db_fwrite_long_raw_(uint32_t f, uint32_t v) {
    for (int sh = 24; sh >= 0; sh -= 8)
        if (watcall(game::fputc_addr, v >> sh & 0xff, f) == 0xffffffff) return -1;
    return 0;
}
int32_t db_assoc_load_dir_entry_(uint32_t f, uint32_t* e, uint32_t size) {
    if (size != 0x10) return -1;
    for (int k = 0; k < 4; k++)
        if (watcall(game::gnw_db_fread_long_raw_addr, f, u(e + k)) != 0) return -1;
    return 0;
}
int32_t db_assoc_save_dir_entry_(uint32_t f, const uint32_t* e, uint32_t size) {
    if (size != 0x10) return -1;
    for (int k = 0; k < 4; k++)
        if (watcall(game::gnw_db_fwrite_long_raw_addr, f, e[k]) != 0) return -1;
    return 0;
}
uint32_t db_filelength_(uint32_t s) {
    if (!s) return 0xffffffff;
    if (D(s, 4) & 4) return watcall(game::filelength_addr, D(D(s, 0xc), 0x10));
    return D(s, 0xc);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(fopen_flags) { return db_fopen_flags_(a.eax, a.edx); }
ADAPTER(read) { return db_read_(a.eax, a.edx, a.ebx); }
ADAPTER(init) { return db_init_(a.eax, a.edx, a.ebx); }
ADAPTER(total) { (void)a; return (uint32_t)db_total_(); }
ADAPTER(close) { return (uint32_t)db_close_(a.eax); }
ADAPTER(fopen) { return db_fopen_(a.eax, (const char*)a.edx); }
ADAPTER(fread) { return db_fread_((uint8_t*)a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(fgetc) { return db_fgetc_(a.eax); }
ADAPTER(fgets) { return db_fgets_((char*)a.eax, a.edx, a.ebx); }
ADAPTER(fseek) { return (uint32_t)db_fseek_(a.eax, (int32_t)a.edx, a.ebx); }
ADAPTER(ftell) { return db_ftell_(a.eax); }
ADAPTER(rewind) { db_rewind_(a.eax); return 0; }
ADAPTER(fputc) { return db_fputc_(a.eax, a.edx); }
ADAPTER(fread_short) { return (uint32_t)db_fread_short_(a.eax, (uint16_t*)a.edx); }
ADAPTER(fread_int) { return (uint32_t)db_fread_int_(a.eax, (uint32_t*)a.edx); }
ADAPTER(fwrite_byte) { return (uint32_t)db_fwrite_byte_(a.eax, (uint8_t)a.edx); }
ADAPTER(fwrite_short) { return (uint32_t)db_fwrite_short_(a.eax, (uint16_t)a.edx); }
ADAPTER(fwrite_long) { return db_fwrite_long_(a.eax, a.edx); }
ADAPTER(fread_long_raw) { return (uint32_t)db_fread_long_raw_(a.eax, (uint32_t*)a.edx); }
ADAPTER(fwrite_long_raw) { return (uint32_t)db_fwrite_long_raw_(a.eax, a.edx); }
ADAPTER(fread_short_raw) { return (uint32_t)db_fread_short_raw_(a.eax, (uint16_t*)a.edx); }
ADAPTER(load_dir_entry) { return (uint32_t)db_assoc_load_dir_entry_(a.eax, (uint32_t*)a.edx, a.ebx); }
ADAPTER(save_dir_entry) { return (uint32_t)db_assoc_save_dir_entry_(a.eax, (const uint32_t*)a.edx, a.ebx); }
ADAPTER(filelength) { return db_filelength_(a.eax); }
ADAPTER(create_database) { return (uint32_t)db_create_database_((uint32_t*)a.eax); }
ADAPTER(init_database) { return (uint32_t)db_init_database_(a.eax, a.edx, a.ebx); }
ADAPTER(close_database) { db_close_database_(a.eax); return 0; }
ADAPTER(init_patches) { return (uint32_t)db_init_patches_(a.eax, (const char*)a.edx); }
ADAPTER(close_patches) { db_close_patches_(a.eax); return 0; }
ADAPTER(create_hash_table) { return (uint32_t)db_create_hash_table_(a.eax); }
ADAPTER(reset_hash_table) { return (uint32_t)db_reset_hash_table_(a.eax); }
ADAPTER(build_hash_table) { return (uint32_t)db_build_hash_table_(a.eax, a.edx); }
ADAPTER(add_hash_entry) { return (uint32_t)db_add_hash_entry_to_database_(a.eax, a.edx, a.ebx); }
ADAPTER(hash_set_bit) { return (uint32_t)db_hash_set_bit_(a.eax, (int32_t)a.edx, (uint8_t)a.ebx); }
ADAPTER(search_hash) { return (uint32_t)db_search_hash_table_(a.eax, a.edx, a.ebx, (uint8_t*)a.ecx); }
ADAPTER(hash_index) { return (uint32_t)db_hash_string_to_index_(a.eax, a.edx, (uint32_t*)a.ebx); }
ADAPTER(add_fp_rec) { return db_add_fp_rec_(a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(fclose) { return (uint32_t)db_fclose_(a.eax); }
ADAPTER(find_empty) { return (uint32_t)db_find_empty_position_((uint32_t*)a.eax); }
ADAPTER(find_dir_entry) { return (uint32_t)db_find_dir_entry_((char*)a.eax, (uint32_t*)a.edx); }
ADAPTER(db_malloc) { G(uint32_t, 0x45c490) = 1; return watcall(G(uint32_t, 0x45c494), a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(db_free) { return watcall(G(uint32_t, 0x45c49c), a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(default_malloc) { return watcall(game::malloc_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(default_strdup) { return watcall(game::strdup_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(default_free) { return watcall(game::free_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(preload_buffer) { db_preload_buffer_(a.eax); return 0; }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_eax16(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.eax, 16}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_edx4(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.edx, 4}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_edx16(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.edx, 16}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_ebx4(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.ebx, 4}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_ecx1(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.ecx, 1}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_eax4(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.eax, 4}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_fread(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.eax, a.eax ? a.edx * a.ebx : 0};
    return 1 + heap_footprint(a, r + 1, max - 1);
}
static int fp_fgets(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.eax, a.eax ? a.edx : 0}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_read(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.edx, a.edx ? a.ebx : 0}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_dir_entry(const WatcomArgs& a, PortRegion* r, int max) {
    r[0] = {(void*)a.eax, a.eax ? (uint32_t)strlen((char*)a.eax) + 1 : 0};
    r[1] = {(void*)a.edx, 16};
    return 2 + heap_footprint(a, r + 2, max - 2);
}

// (the stream functions touch the file layer's FILEs and the OS: their shadow check runs with the OS replayed)
PORT_FN(gnw_db_fopen_flags, fopen_flags_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x83, 0xec)
PORT_FN(gnw_db_read, read_in, 0, fp_read, 0, 0x51, 0x56, 0x89, 0xd6, 0xba)
PORT_FN(gnw_db_init, init_in, 0, fp_heap, 0, 0x56, 0x57, 0x83, 0xec, 0x04)
PORT_FN(gnw_db_total, total_in, 0, 0, 0, 0x52, 0x31, 0xd2, 0x31, 0xc0)
PORT_FN(gnw_db_close, close_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(gnw_db_fopen, fopen_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_db_fread, fread_in, 0, fp_fread, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_db_fgetc, fgetc_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_db_fgets, fgets_in, 0, fp_fgets, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_db_fseek, fseek_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(gnw_db_ftell, ftell_in, 0, 0, 0, 0x53, 0x52, 0xbb, 0xff, 0xff)
PORT_FN(gnw_db_rewind, rewind_in, 0, fp_heap, PORT_VOID, 0x52, 0x85, 0xc0, 0x0f, 0x84)
PORT_FN(gnw_db_fputc, fputc_in, 0, fp_heap, 0, 0x85, 0xd2, 0x74, 0x0e, 0xf6)
PORT_FN(gnw_db_fread_short, fread_short_in, 0, fp_edx4, 0, 0x53, 0x51, 0x83, 0xec, 0x04)
PORT_FN(gnw_db_fread_int, fread_int_in, 0, fp_edx4, 0, 0x53, 0x51, 0x83, 0xec, 0x04)
PORT_FN(gnw_db_fwrite_byte, fwrite_byte_in, 0, fp_heap, 0, 0x53, 0x31, 0xdb, 0x88, 0xd3)
PORT_FN(gnw_db_fwrite_short, fwrite_short_in, 0, fp_heap, 0, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(gnw_db_fwrite_long, fwrite_long_in, 0, fp_heap, 0, 0x53, 0x51, 0x83, 0xec, 0x08)
PORT_FN(gnw_db_fread_long_raw, fread_long_raw_in, 0, fp_edx4, 0, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(gnw_db_fwrite_long_raw, fwrite_long_raw_in, 0, fp_heap, 0, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(gnw_db_fread_short_raw, fread_short_raw_in, 0, fp_edx4, 0, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(gnw_db_assoc_load_dir_entry, load_dir_entry_in, 0, fp_edx16, 0, 0x56, 0x57, 0x89, 0xc6, 0x89)
PORT_FN(gnw_db_assoc_save_dir_entry, save_dir_entry_in, 0, fp_heap, 0, 0x56, 0x57, 0x89, 0xc6, 0x89)
PORT_FN(gnw_db_filelength, filelength_in, 0, 0, 0, 0x52, 0xba, 0xff, 0xff, 0xff)
PORT_FN(gnw_db_create_database, create_database_in, 0, fp_eax4, 0, 0x53, 0x51, 0x52, 0x56, 0x89)
PORT_FN(gnw_db_init_database, init_database_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_db_close_database, close_database_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x57, 0x55)
PORT_FN(gnw_db_init_patches, init_patches_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x89)
PORT_FN(gnw_db_close_patches, close_patches_in, 0, fp_heap, PORT_VOID, 0x52, 0x89, 0xc2, 0x85, 0xc0)
PORT_FN(gnw_db_create_hash_table, create_hash_table_in, 0, fp_heap, 0, 0x51, 0x52, 0x89, 0xc2, 0x83)
PORT_FN(gnw_db_reset_hash_table, reset_hash_table_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x57, 0x89)
PORT_FN(gnw_db_build_hash_table, build_hash_table_in, 0, fp_heap, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_db_add_hash_entry_to_database, add_hash_entry_in, 0, fp_heap, 0, 0x51, 0x83, 0xec, 0x04, 0x89)
PORT_FN(gnw_db_hash_set_bit, hash_set_bit_in, 0, fp_heap, 0, 0x51, 0x56, 0x57, 0x83, 0xec)
PORT_FN(gnw_db_search_hash_table, search_hash_in, 0, fp_ecx1, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_db_hash_string_to_index, hash_index_in, 0, fp_ebx4, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_db_add_fp_rec, add_fp_rec_in, 0, fp_heap, 0, 0x56, 0x57, 0x55, 0x83, 0xec)
PORT_FN(gnw_db_fclose, fclose_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x89, 0xc1)
PORT_FN(gnw_db_find_empty_position, find_empty_in, 0, fp_eax4, 0, 0x53, 0x52, 0x56, 0x57, 0x8b)
PORT_FN(gnw_db_find_dir_entry, find_dir_entry_in, 0, fp_dir_entry, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(gnw_db_malloc, db_malloc_in, 0, fp_heap, 0, 0xc7, 0x05, 0x90, 0xc4, 0x45)
PORT_FN(gnw_db_free, db_free_in, 0, fp_heap, 0, 0xff, 0x15, 0x9c, 0xc4, 0x45)
PORT_FN(gnw_db_default_malloc, default_malloc_in, 0, fp_heap, 0, 0xe9, 0x43, 0x09, 0x01, 0x00)
PORT_FN(gnw_db_default_strdup, default_strdup_in, 0, fp_heap, 0, 0xe9, 0xd7, 0x8c, 0x00, 0x00)
PORT_FN(gnw_db_default_free, default_free_in, 0, fp_heap, 0, 0xe9, 0x9c, 0x0a, 0x01, 0x00)
PORT_FN(gnw_db_preload_buffer, preload_buffer_in, 0, fp_heap, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x83)
