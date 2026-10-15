// fuzz_joy -- made-up joysticks for the joystick module's fuzz (stage 2.4c): winmm's joyGetNumDevs,
// joyGetDevCapsA and joyGetPosEx, answering from one block (g_joy) a case sets up and registers as a compared
// region, its log of calls included. Each joyGetPosEx read moves the stick on a step (the case's), so a
// series of polls sees it move; a device can be unplugged (JOYERR_UNPLUGGED) or out of range.
#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <string.h>
#include "fuzz.h"

namespace {
enum : uint32_t { k_devs = 16, k_log = 64 };
const uint32_t JOYERR_NOERROR = 0, MMSYSERR_NODRIVER = 6, MMSYSERR_INVALPARAM = 11, JOYERR_PARMS = 165,
               JOYERR_UNPLUGGED = 167;
struct FakeJoy {
    uint32_t plugged;
    uint32_t xmin, xmax, ymin, ymax, buttons, axes;
    uint32_t x, y, z, b;        // where it is, which buttons are down
    int32_t dx, dy;             // how far each read moves it
    uint32_t reads;
    char name[32];
};
struct FakeJoys {
    uint32_t num_devs;          // what joyGetNumDevs says
    uint32_t calls;
    FakeJoy dev[k_devs];
    uint32_t log_count;
    uint32_t log[k_log][4];
};
FakeJoys g_joy;
void note(uint32_t kind, uint32_t a, uint32_t b, uint32_t c) {
    g_joy.calls++;
    if (g_joy.log_count >= k_log) return;
    uint32_t* e = g_joy.log[g_joy.log_count++];
    e[0] = kind; e[1] = a; e[2] = b; e[3] = c;
}
uint32_t clamp(int64_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : v > hi ? hi : (uint32_t)v; }
}  // namespace

uint32_t __stdcall fake_joyGetNumDevs() { note(1, 0, 0, 0); return g_joy.num_devs; }
// JOYCAPSA (0x194 bytes): wMid, wPid, szPname[32], wXmin.. (dwords from +0x24): xmin, xmax, ymin, ymax, zmin, zmax,
// numbuttons, periodmin, periodmax, rmin, rmax, umin, umax, vmin, vmax, caps, maxaxes, numaxes, maxbuttons, ...
uint32_t __stdcall fake_joyGetDevCapsA(uint32_t id, uint8_t* caps, uint32_t size) {
    note(2, id, size, 0);
    if (id >= k_devs || !caps) return MMSYSERR_INVALPARAM;
    if (id >= g_joy.num_devs) return MMSYSERR_NODRIVER;
    const FakeJoy& j = g_joy.dev[id];
    if (!j.plugged) return JOYERR_UNPLUGGED;
    uint8_t c[0x194] = {};
    *(uint16_t*)c = 0x45e;                                 // (a manufacturer and product)
    *(uint16_t*)(c + 2) = (uint16_t)(0x10 + id);
    memcpy(c + 4, j.name, 32);
    uint32_t* d = (uint32_t*)(c + 0x24);
    d[0] = j.xmin; d[1] = j.xmax; d[2] = j.ymin; d[3] = j.ymax; d[4] = 0; d[5] = 0xffff;
    d[6] = j.buttons; d[7] = 10; d[8] = 1000;
    d[15] = 0; d[16] = j.axes; d[17] = j.axes; d[18] = j.buttons;
    memcpy(caps, c, size < sizeof c ? size : sizeof c);
    return JOYERR_NOERROR;
}
// JOYINFOEX (52 bytes): dwSize, dwFlags, dwXpos, dwYpos, dwZpos, dwRpos, dwUpos, dwVpos, dwButtons,
// dwButtonNumber, dwPOV, dwReserved1, dwReserved2
uint32_t __stdcall fake_joyGetPosEx(uint32_t id, uint32_t* info) {
    note(3, id, info ? info[0] : 0, info ? info[1] : 0);
    if (id >= k_devs || !info) return MMSYSERR_INVALPARAM;
    if (id >= g_joy.num_devs) return MMSYSERR_NODRIVER;
    FakeJoy& j = g_joy.dev[id];
    if (!j.plugged) return JOYERR_UNPLUGGED;
    if (info[0] != 52) return JOYERR_PARMS;
    j.reads++;
    j.x = clamp((int64_t)j.x + j.dx, j.xmin, j.xmax);
    j.y = clamp((int64_t)j.y + j.dy, j.ymin, j.ymax);
    if (j.reads % 3 == 0) j.b ^= 1u << (j.reads % (j.buttons ? j.buttons : 1));
    info[2] = j.x; info[3] = j.y; info[4] = j.z; info[5] = 0; info[6] = 0; info[7] = 0;
    info[8] = j.b; info[9] = 0;
    for (uint32_t k = 0; k < 32; k++) if (j.b >> k & 1) info[9]++;
    info[10] = 0xffff;
    return JOYERR_NOERROR;
}

void fuzz_joy_reset(Rng& r, FuzzCase& c) {
    memset(&g_joy, 0, sizeof g_joy);
    g_joy.num_devs = r.chance(10) ? 0 : r.chance(80) ? (uint32_t)r.range(1, 2) : 16;
    for (uint32_t i = 0; i < k_devs; i++) {
        FakeJoy& j = g_joy.dev[i];
        j.plugged = r.chance(i < 2 ? 85 : 20) ? 1 : 0;
        j.xmin = r.chance(80) ? 0 : (uint32_t)r.range(0, 1000);
        j.xmax = r.chance(80) ? 0xffff : j.xmin + (uint32_t)r.range(0, 70000);
        j.ymin = r.chance(80) ? 0 : (uint32_t)r.range(0, 1000);
        j.ymax = r.chance(80) ? 0xffff : j.ymin + (uint32_t)r.range(0, 70000);
        j.buttons = (uint32_t)(r.chance(70) ? r.range(2, 4) : r.range(0, 32));
        j.axes = (uint32_t)r.range(2, 6);
        const int pos = r.range(0, 4);                       // centred, at an edge, or anywhere
        j.x = pos == 0 ? (j.xmin + j.xmax) / 2 : pos == 1 ? j.xmin : pos == 2 ? j.xmax : (uint32_t)r.range((int)j.xmin, (int)(j.xmax & 0x7fffffff));
        j.y = pos == 0 ? (j.ymin + j.ymax) / 2 : pos == 3 ? j.ymax : (uint32_t)r.range((int)j.ymin, (int)(j.ymax & 0x7fffffff));
        j.dx = r.chance(50) ? 0 : r.range(-9000, 9000);
        j.dy = r.chance(50) ? 0 : r.range(-9000, 9000);
        j.b = r.chance(60) ? 0 : (uint32_t)r.range(0, 15);
        strcpy(j.name, r.chance(50) ? "Gamepad" : "A joystick with a long name, cut");
    }
    c.regions.push_back({&g_joy, sizeof g_joy});
    c.region_names.push_back("the fake joysticks");
}
