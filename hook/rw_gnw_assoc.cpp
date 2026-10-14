// bmport -- stage 2.2b: GNW's associative arrays: sorted (case-insensitive) string keys, each with an
// optional fixed-size value, and their load from a file (the half the game reaches).
//
//   assoc {0xfebafeba, count, capacity, value size, load/save/... hooks (5 dwords), entries}: 0x28 bytes;
//   entry {key, value}. The memory procs at 0x45c5a8 (malloc) / 0x45c5ac (realloc) / 0x45c5b0 (free).
//   File: big-endian count, capacity, value size, (entries: ignored), then per entry a length byte, the key
//   (fgets), and the value (the load hook, or fread).
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_magic = 0xfebafeba;
struct Entry { char* key; void* value; };
struct Assoc { uint32_t magic; int32_t count, capacity; uint32_t value_size; uint32_t hooks[5]; Entry* entries; };
uint32_t a_malloc(uint32_t n) { return watcall(G(uint32_t, 0x45c5a8), n); }
void a_free(uint32_t p) { watcall(G(uint32_t, 0x45c5b0), p); }

int32_t assoc_init_(Assoc* a, int32_t capacity, uint32_t value_size, const uint32_t* hooks) {
    int32_t r = 0;
    a->capacity = capacity;
    a->value_size = value_size;
    a->count = 0;
    if (hooks) memcpy(a->hooks, hooks, 20);
    else memset(a->hooks, 0, 16);                   // (the fifth is left as it was)
    if (a->capacity) {
        a->entries = (Entry*)a_malloc((uint32_t)capacity << 3);
        if (!a->entries) r = -1;
    } else a->entries = 0;
    if (r != -1) a->magic = k_magic;
    return r;
}

// Every key and value, the entries, and the record cleared
int32_t assoc_free_(Assoc* a) {
    if (a->magic != k_magic) return -1;
    for (int32_t i = 0; i < a->count; i++) {
        if (a->entries[i].key) a_free(u(a->entries[i].key));
        if (a->entries[i].value) a_free(u(a->entries[i].value));
    }
    if (a->entries) a_free(u(a->entries));
    watcall(game::memset_addr, u(a), 0, 0x28);
    return 0;
}

// Binary search: 0 and *at the key's index, or -1 and *at where it would go
int32_t assoc_find_index_for_key_(Assoc* a, const char* key, int32_t* at) {
    if (a->magic != k_magic) return -1;
    if (a->count == 0) { *at = 0; return -1; }
    int32_t hi = a->count - 1, lo = 0, mid = 0, cmp = 0;
    while (hi >= lo) {
        mid = (hi + lo) >> 1;
        cmp = (int32_t)watcall(game::stricmp_addr, u(key), u(a->entries[mid].key));
        if (cmp == 0) break;
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    if (cmp == 0) { *at = mid; return 0; }
    *at = cmp < 0 ? mid : mid + 1;
    return -1;
}
int32_t assoc_search_(Assoc* a, const char* key) {
    int32_t at;
    if (a->magic != k_magic) return -1;
    if (watcall(game::gnw_assoc_find_index_for_key_addr, u(a), u(key), u(&at)) != 0) return -1;
    return at;
}

// The next key (after `from`, or the first at or after `prefix` when from is -1) that is `prefix` itself,
// or `prefix` followed by " (", " [" or "/TL"; else -1
int32_t assoc_find_prefix_(Assoc* a, const char* prefix, int32_t from) {
    if (a->magic != k_magic) return -1;
    int32_t at = from;
    if (from == -1) watcall(game::gnw_assoc_find_index_for_key_addr, u(a), u(prefix), u(&at));
    else at = from + 1;
    if (at >= a->count) return -1;
    const uint32_t n = (uint32_t)strlen(prefix);
    const char* key = a->entries[at].key;
    if (watcall(game::strnicmp_addr, u(key), u(prefix), n) != 0) return -1;
    const char* t = key + n;
    if (t[0] == 0 || (t[0] == ' ' && t[1] == '(') || (t[0] == ' ' && t[1] == '[') ||
        (t[0] == '/' && t[1] == 'T' && t[2] == 'L'))
        return at;
    return -1;
}

// A big-endian int from four fgetc's; -1 at the end of the file
int32_t assoc_read_int32_(uint32_t f, int32_t* out) {
    int32_t c = (int32_t)watcall(game::fgetc_addr, f);
    if (c == -1) return -1;
    uint32_t v = (uint32_t)c;
    for (int k = 0; k < 3; k++) {
        c = (int32_t)watcall(game::fgetc_addr, f);
        if (c == -1) return -1;
        v = v << 8 | ((uint32_t)c & 0xff);
    }
    *out = (int32_t)v;
    return 0;
}
int32_t assoc_read_header_(uint32_t f, Assoc* a) {
    int32_t v;
    uint32_t* fields[4] = {(uint32_t*)&a->count, (uint32_t*)&a->capacity, &a->value_size, (uint32_t*)&a->entries};
    for (uint32_t* p : fields) {
        if (watcall(game::gnw_assoc_read_int32_addr, f, u(&v)) != 0) return -1;
        *p = (uint32_t)v;
    }
    return 0;
}

// Replace the array's contents with a file's
int32_t assoc_load_(uint32_t f, Assoc* a, uint32_t hook_arg) {
    if (a->magic != k_magic) return -1;
    for (int32_t i = 0; i < a->count; i++) {
        if (a->entries[i].key) a_free(u(a->entries[i].key));
        if (a->entries[i].value) a_free(u(a->entries[i].value));
    }
    if (a->entries) a_free(u(a->entries));
    if (watcall(game::gnw_assoc_read_header_addr, f, u(a)) != 0) return -1;
    a->entries = 0;
    if (a->capacity <= 0) return 0;
    a->entries = (Entry*)a_malloc((uint32_t)a->capacity << 3);
    if (!a->entries) return -1;
    for (int32_t i = 0; i < a->count; i++) { a->entries[i].key = 0; a->entries[i].value = 0; }
    for (int32_t i = 0; i < a->count; i++) {
        const int32_t len = (int32_t)watcall(game::fgetc_addr, f);
        if (len == -1) return -1;
        a->entries[i].key = (char*)a_malloc((uint32_t)len + 1);
        if (!a->entries[i].key) return -1;
        if (!watcall(game::fgets_addr, u(a->entries[i].key), (uint32_t)len + 1, f)) return -1;
        if (!a->value_size) continue;
        a->entries[i].value = (void*)a_malloc(a->value_size);
        if (!a->entries[i].value) return -1;
        if (a->hooks[0]) {
            if (watcall(a->hooks[0], f, u(a->entries[i].value), a->value_size, hook_arg) != 0) return -1;
        } else if (watcall(game::fread_addr, u(a->entries[i].value), a->value_size, 1, f) != 1) return -1;
    }
    return 0;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(default_malloc) { return watcall(game::malloc_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(default_realloc) { return watcall(game::realloc_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(default_free) { return watcall(game::free_addr, a.eax, a.edx, a.ebx, a.ecx); }
ADAPTER(init) { return (uint32_t)assoc_init_((Assoc*)a.eax, (int32_t)a.edx, a.ebx, (const uint32_t*)a.ecx); }
ADAPTER(free) { return (uint32_t)assoc_free_((Assoc*)a.eax); }
ADAPTER(find_index) { return (uint32_t)assoc_find_index_for_key_((Assoc*)a.eax, (const char*)a.edx, (int32_t*)a.ebx); }
ADAPTER(search) { return (uint32_t)assoc_search_((Assoc*)a.eax, (const char*)a.edx); }
ADAPTER(find_prefix) { return (uint32_t)assoc_find_prefix_((Assoc*)a.eax, (const char*)a.edx, (int32_t)a.ebx); }
ADAPTER(read_int32) { return (uint32_t)assoc_read_int32_(a.eax, (int32_t*)a.edx); }
ADAPTER(read_header) { return (uint32_t)assoc_read_header_(a.eax, (Assoc*)a.edx); }
ADAPTER(load) { return (uint32_t)assoc_load_(a.eax, (Assoc*)a.edx, a.ebx); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }
static int fp_assoc(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.eax, 0x28}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_at(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.ebx, 4}; return 1; }
static int fp_int(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.edx, 4}; return 1 + heap_footprint(a, r + 1, max - 1); }
static int fp_file_assoc(const WatcomArgs& a, PortRegion* r, int max) { r[0] = {(void*)a.edx, 0x28}; return 1 + heap_footprint(a, r + 1, max - 1); }

PORT_FN(gnw_assoc_default_malloc, default_malloc_in, 0, fp_heap, 0, 0xe9, 0xf7, 0x8a, 0x00, 0x00)
PORT_FN(gnw_assoc_default_realloc, default_realloc_in, 0, fp_heap, 0, 0xe9, 0xde, 0x8b, 0x00, 0x00)
PORT_FN(gnw_assoc_default_free, default_free_in, 0, fp_heap, 0, 0xe9, 0x50, 0x8c, 0x00, 0x00)
PORT_FN(gnw_assoc_init, init_in, 0, fp_assoc, 0, 0x56, 0x57, 0x55, 0x89, 0xc5)
PORT_FN(gnw_assoc_free, free_in, 0, fp_assoc, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_assoc_find_index_for_key, find_index_in, 0, fp_at, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_assoc_search, search_in, 0, 0, 0, 0x53, 0x83, 0xec, 0x04, 0x81)
PORT_FN(gnw_assoc_find_prefix, find_prefix_in, 0, 0, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(gnw_assoc_read_int32, read_int32_in, 0, fp_int, 0, 0x53, 0x51, 0x89, 0xc3, 0x89)
PORT_FN(gnw_assoc_read_header, read_header_in, 0, fp_file_assoc, 0, 0x53, 0x51, 0x83, 0xec, 0x04)
PORT_FN(gnw_assoc_load, load_in, 0, fp_file_assoc, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
