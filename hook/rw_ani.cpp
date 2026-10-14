// bmport -- rewrites from ani.c (the .ANI sprite frames and sequences).
//
// ani_frame_info was the first rewrite through the generated machinery (watcom.h, game_api.h): four
// register arguments and one on the stack, and an error path that calls back into original code.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"

// The loaded frames: 12-byte records, 0x461b6c -> AniFrame[ani_frame_count (0x461b68)].
#pragma pack(push, 1)
struct AniFrame {
    int16_t ecx_out;           // +0  handed back through ECX
    int16_t stack_out;         // +2  through the stack argument
    int16_t edx_out;           // +4  through EDX
    int16_t ebx_out;           // +6  through EBX
    void* bitmap;              // +8
};
#pragma pack(pop)
#define ani_frame_count G(int, 0x461b68)
#define ani_frames      G(AniFrame*, 0x461b6c)

typedef int(__cdecl* sprintf_t)(char*, const char*, ...);

// ani_frame_info (0x41c5e0): a frame's four 16-bit values (size and hotspot; each written through its
// pointer when that isn't null) and its bitmap. An unknown frame, or one without a bitmap, is fatal:
// the message goes to the debug log (clue) and the game exits (misc_fatal_exit 0x69).
static uint32_t ani_frame_info(int frameno, int* edx_out, int* ebx_out, int* ecx_out, int* stack_out) {
    char msg[100];
    if (frameno < 0 || frameno >= ani_frame_count) {
        ((sprintf_t)game::sprintf_addr)(msg, (const char*)0x459e50, frameno);   // "undefined frameno: %u"
        game::clue((uint32_t)msg);
        game::misc_fatal_exit(0x69);
        return 0;
    }
    const AniFrame& f = ani_frames[frameno];
    if (edx_out) *edx_out = f.edx_out;
    if (ebx_out) *ebx_out = f.ebx_out;
    if (ecx_out) *ecx_out = f.ecx_out;
    if (stack_out) *stack_out = f.stack_out;
    if (!f.bitmap) {
        ((sprintf_t)game::sprintf_addr)(msg, (const char*)0x459e2e, frameno);   // "undefined .bitmap for frameno: %u"
        game::clue((uint32_t)msg);
        game::misc_fatal_exit(0x69);
    }
    return (uint32_t)ani_frames[frameno].bitmap;
}

static uint32_t __cdecl ani_frame_info_in(const WatcomArgs& a) {
    return ani_frame_info((int)a.eax, (int*)a.edx, (int*)a.ebx, (int*)a.ecx, (int*)a.stack[0]);
}
// what it writes outside the static data: its four out-pointers
static int ani_frame_info_fp(const WatcomArgs& a, PortRegion* r, int max) {
    void* p[4] = {(void*)a.edx, (void*)a.ebx, (void*)a.ecx, (void*)a.stack[0]};
    int n = 0;
    for (void* q : p) if (q && n < max) r[n++] = {q, 4};
    return n;
}
PORT_FN(ani_frame_info, ani_frame_info_in, 4, ani_frame_info_fp, 0,
        0x56, 0x57, 0x55, 0x89, 0xe5, 0x81, 0xec, 0xdc, 0, 0, 0)   // push esi; push edi; push ebp; mov ebp,esp; sub esp,0xdc
