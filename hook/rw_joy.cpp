// bmport -- rewrites from the joystick module: up to 10 winmm joysticks polled through joyGetPosEx, their
// positions scaled to 0..100 through the ranges joyGetDevCapsA reported, the previous frame's values kept for
// edge detection, plus the debug test screen and the product-name lookup.
//
// The winmm imports go through their IAT slots, as the original's `call dword ptr cs:[slot]` (input.cpp
// patches these slots to the SDL2 gamepads and records/replays them through the session):
//   0x4a71c4 joyGetDevCapsA(id, caps, size), 0x4a71c8 joyGetNumDevs(), 0x4a71cc joyGetPosEx(id, info)
//
//   0x46309c JoyState[10] (0x38 bytes each; up to 0x4632cc)
//   0x4632cc JOYCAPSA[10] (0x194 bytes each; up to 0x46404c)
//   0x464294 joy_count: joysticks used (joyGetNumDevs clamped to 10, signed)
//   0x464298 joy_num_devs: joyGetNumDevs' raw result
//
// Shadowing: hook/osreplay.cpp replays only kernel32 file/time/heap imports and timeGetTime, NOT the winmm
// joystick ones; those are recorded/replayed by the session (input.cpp: session_io), so calling them twice
// would put two records in a recording. Everything that reaches an import is PORT_NO_SHADOW.
#include "bmport.h"
#include "game_api.h"
#include "port.h"

#pragma pack(push, 1)
// One joystick's state (0x46309c + n * 0x38)
struct JoyState {
    int32_t enabled;           // +0   polled at all (set by joy_caps; joy_test_screen sets joystick 0's)
    int32_t connected;         // +4   the last joyGetPosEx succeeded
    int32_t xmin, xmax;        // +8, +c   from JOYCAPSA wXmin / wXmax (compared signed)
    int32_t ymin, ymax;        // +10, +14 from wYmin / wYmax
    int32_t raw_x, raw_y;      // +18, +1c JOYINFOEX dwXpos / dwYpos (clamped into the range when it is valid)
    int32_t x, y;              // +20, +24 scaled 0..100 (50 when the read failed)
    int32_t buttons;           // +28  dwButtons (0 when the read failed)
    int32_t prev_x, prev_y;    // +2c, +30 last poll's x, y
    int32_t prev_buttons;      // +34
};
// winmm's JOYCAPSA (0x194 bytes); the code reads szPname and the X/Y ranges
struct JoyCapsA {
    uint16_t wMid, wPid;       // +0
    char szPname[32];          // +4   joy_get_name's string
    uint32_t wXmin, wXmax;     // +24, +28
    uint32_t wYmin, wYmax;     // +2c, +30
    uint8_t rest[0x194 - 0x34];   // Z range, buttons, periods, R/U/V, caps, axes, reg key, OEM VxD
};
// winmm's JOYINFOEX (0x34 bytes); the code reads dwXpos, dwYpos and dwButtons
struct JoyInfoEx {
    uint32_t dwSize;           // +0   0x34
    uint32_t dwFlags;          // +4   0x83: JOY_RETURNX | JOY_RETURNY | JOY_RETURNBUTTONS
    uint32_t dwXpos, dwYpos;   // +8, +c
    uint32_t dwZpos, dwRpos, dwUpos, dwVpos;   // +10..+1c
    uint32_t dwButtons;        // +20
    uint32_t dwButtonNumber;   // +24
    uint32_t dwPOV;            // +28
    uint32_t dwReserved1, dwReserved2;         // +2c, +30
};
#pragma pack(pop)
static_assert(sizeof(JoyState) == 0x38, "JoyState");
static_assert(sizeof(JoyCapsA) == 0x194, "JoyCapsA");
static_assert(sizeof(JoyInfoEx) == 0x34, "JoyInfoEx");

#define joy_states    ((JoyState*)0x46309c)
#define joy_capsa     ((JoyCapsA*)0x4632cc)
#define joy_count     G(int32_t, 0x464294)
#define joy_num_devs  G(uint32_t, 0x464298)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
typedef uint32_t(__stdcall* joyGetDevCapsA_f)(uint32_t, void*, uint32_t);
typedef uint32_t(__stdcall* joyGetNumDevs_f)();
typedef uint32_t(__stdcall* joyGetPosEx_f)(uint32_t, void*);
#define iat_joyGetDevCapsA G(joyGetDevCapsA_f, 0x4a71c4)
#define iat_joyGetNumDevs  G(joyGetNumDevs_f, 0x4a71c8)
#define iat_joyGetPosEx    G(joyGetPosEx_f, 0x4a71cc)

uint32_t debug_print(int n, const uint32_t* args) { return cdecl_call(game::gnw_debug_print_addr, n, args); }
inline JoyState* state(uint32_t n) { return (JoyState*)(0x46309c + n * 0x38); }   // imul: wraps

// joy_get 0x429520 (eax = joystick, edx/ebx/ecx = x, y, buttons out, each skipped when null): the scaled
// values. No range check. EAX: the last non-null out-pointer (ecx, else ebx, else edx), else joystick * 0x38.
uint32_t joy_get_(uint32_t n, int32_t* x, int32_t* y, int32_t* b) {
    JoyState* s = state(n);
    uint32_t eax = n * 0x38;
    if (x) { *x = s->x; eax = u(x); }
    if (y) { *y = s->y; eax = u(y); }
    if (b) { *b = s->buttons; eax = u(b); }
    return eax;
}

// joy_get_prev 0x42957e: the same for the previous poll's values (+2c..+34).
uint32_t joy_get_prev_(uint32_t n, int32_t* x, int32_t* y, int32_t* b) {
    JoyState* s = state(n);
    uint32_t eax = n * 0x38;
    if (x) { *x = s->prev_x; eax = u(x); }
    if (y) { *y = s->prev_y; eax = u(y); }
    if (b) { *b = s->prev_buttons; eax = u(b); }
    return eax;
}

// joy_get_raw 0x4295dc (eax = joystick, edx/ebx = raw x, y out, skipped when null). EAX: ebx, else edx,
// else joystick * 0x38.
uint32_t joy_get_raw_(uint32_t n, int32_t* x, int32_t* y) {
    JoyState* s = state(n);
    uint32_t eax = n * 0x38;
    if (x) { *x = s->raw_x; eax = u(x); }
    if (y) { *y = s->raw_y; eax = u(y); }
    return eax;
}

// joy_is_connected 0x429628: the connected flag (+4). No range check.
uint32_t joy_is_connected_(uint32_t n) { return (uint32_t)state(n)->connected; }

// joy_caps 0x42965c: joyGetDevCapsA(n, &caps[n], 0x194) -- the result IGNORED: on failure the caps entry
// keeps whatever it held (static data, zero at start) -- then enabled = 1 and the X/Y ranges copied from
// it. No range check. EAX: the state's address.
uint32_t joy_caps_(uint32_t n) {
    JoyState* s = state(n);
    JoyCapsA* c = (JoyCapsA*)(0x4632cc + n * 0x194);
    iat_joyGetDevCapsA(n, c, 0x194);
    s->enabled = 1;
    s->xmin = (int32_t)c->wXmin;
    s->xmax = (int32_t)c->wXmax;
    s->ymin = (int32_t)c->wYmin;
    s->ymax = (int32_t)c->wYmax;
    return u(s);
}

// joy_caps_all 0x4296e2: joy_caps on joysticks 0 .. joy_count - 1 (signed). EAX: the final counter
// (joy_count, or 0 when joy_count <= 0).
uint32_t joy_caps_all_() {
    int32_t i = 0;
    for (; i < joy_count; i++) watcall(game::joy_caps_addr, (uint32_t)i);
    return (uint32_t)i;
}

// joy_initonce 0x42971f: joy_num_devs = joyGetNumDevs(), logged ("joyGetNumDevs() returns %u"); joy_count =
// it, clamped to 10 when greater (signed: a value >= 0x80000000 stays); joy_caps_all; then logged again
// ("joy_initonce(): reporting %u joysticks..." with num_devs, count). EAX: the second print's.
uint32_t joy_initonce_() {
    joy_num_devs = iat_joyGetNumDevs();
    const uint32_t a1[2] = {0x45a844, joy_num_devs};
    debug_print(2, a1);
    joy_count = (int32_t)joy_num_devs;
    if (joy_count > 10) joy_count = 10;
    watcall(game::joy_caps_all_addr);
    const uint32_t a2[3] = {0x45a860, joy_num_devs, (uint32_t)joy_count};
    return debug_print(3, a2);
}

// joy_poll 0x429790: for each enabled joystick below joy_count: a JOYINFOEX cleared (the game's memset),
// prev = current, joyGetPosEx(n, {0x34, 0x83}). Failure: x = y = 50, buttons 0, connected 0. Success: a
// newly connected one gets joy_caps first; connected = 1, counted; buttons, raw x/y stored; then, only when
// xmax > xmin and ymax > ymin (signed), raw clamped into the range (stored back) and x/y = (raw - min) * 100
// / (max - min) (32-bit wrapping, signed idiv). EAX: the joysticks read successfully.
uint32_t joy_poll_() {
    int32_t ok = 0;
    for (int32_t i = 0; i < joy_count; i++) {
        JoyState* s = state((uint32_t)i);
        if (s->enabled == 0) continue;
        JoyInfoEx info;
        watcall(game::memset_addr, u(&info), 0, 0x34);
        s->prev_x = s->x;
        s->prev_y = s->y;
        s->prev_buttons = s->buttons;
        info.dwSize = 0x34;
        info.dwFlags = 0x83;
        if (iat_joyGetPosEx((uint32_t)i, &info) != 0) {
            s->x = 0x32;
            s->y = 0x32;
            s->buttons = 0;
            s->connected = 0;
            continue;
        }
        if (s->connected == 0) watcall(game::joy_caps_addr, (uint32_t)i);
        s->connected = 1;
        ok++;
        s->buttons = (int32_t)info.dwButtons;
        s->raw_x = (int32_t)info.dwXpos;
        s->raw_y = (int32_t)info.dwYpos;
        if (!(s->xmax > s->xmin && s->ymax > s->ymin)) continue;
        if (s->raw_x < s->xmin) s->raw_x = s->xmin;
        if (s->raw_y < s->ymin) s->raw_y = s->ymin;
        if (s->raw_x > s->xmax) s->raw_x = s->xmax;
        if (s->raw_y > s->ymax) s->raw_y = s->ymax;
        // (max - min can wrap negative; INT_MIN / -1 faults like the original's idiv)
        const int32_t nx = (int32_t)(((uint32_t)s->raw_x - (uint32_t)s->xmin) * 100u);
        const int32_t dx = (int32_t)((uint32_t)s->xmax - (uint32_t)s->xmin);
        const int32_t x = nx / dx;
        const int32_t ny = (int32_t)(((uint32_t)s->raw_y - (uint32_t)s->ymin) * 100u);
        const int32_t dy = (int32_t)((uint32_t)s->ymax - (uint32_t)s->ymin);
        const int32_t y = ny / dy;
        s->x = x;
        s->y = y;
    }
    return (uint32_t)ok;
}

// joy_test_screen 0x4299a0: a debug loop. Sets joystick 0's enabled flag five times (quirk: always 0x46309c,
// never 1..4), then until menu_get_key returns Esc: joy_poll, and for joysticks 0..4 joy_get and joy_get_raw
// (the raw values are fetched but never printed) and "%3u %3u %02x " with x, y, buttons, then the string at
// 0x45a8ba. EAX: menu_get_key's 0x1b.
uint32_t joy_test_screen_() {
    for (int32_t i = 0; i < 5; i++) joy_states[0].enabled = 1;
    uint32_t key;
    for (;;) {
        watcall(game::joy_poll_addr);
        for (int32_t i = 0; i < 5; i++) {
            int32_t x, y, b, rx, ry;   // (always written: the pointers are non-null)
            watcall(game::joy_get_addr, (uint32_t)i, u(&x), u(&y), u(&b));
            watcall(game::joy_get_raw_addr, (uint32_t)i, u(&rx), u(&ry));
            const uint32_t a[4] = {0x45a8ab, (uint32_t)x, (uint32_t)y, (uint32_t)b};
            debug_print(4, a);
        }
        const uint32_t a2[1] = {0x45a8ba};
        debug_print(1, a2);
        key = watcall(game::menu_get_key_addr);
        if (key == 0x1b) break;
    }
    return key;
}

// joy_get_name 0x429a61: caps[n].szPname for 0 <= n < 10 (signed), else the string at 0x45a8bc.
uint32_t joy_get_name_(int32_t n) {
    if (n < 0 || n >= 10) return 0x45a8bc;
    return (uint32_t)n * 0x194 + 0x4632cc + 4;
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(get) { return joy_get_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx, (int32_t*)a.ecx); }
ADAPTER(get_prev) { return joy_get_prev_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx, (int32_t*)a.ecx); }
ADAPTER(get_raw) { return joy_get_raw_(a.eax, (int32_t*)a.edx, (int32_t*)a.ebx); }
ADAPTER(is_connected) { return joy_is_connected_(a.eax); }
ADAPTER(caps) { return joy_caps_(a.eax); }
ADAPTER(caps_all) { (void)a; return joy_caps_all_(); }
ADAPTER(initonce) { (void)a; return joy_initonce_(); }
ADAPTER(poll) { (void)a; return joy_poll_(); }
ADAPTER(test_screen) { (void)a; return joy_test_screen_(); }
ADAPTER(get_name) { return joy_get_name_((int32_t)a.eax); }

}  // namespace

static int fp_out3(const WatcomArgs& a, PortRegion* r, int max) {   // the x, y, buttons out-pointers
    void* p[3] = {(void*)a.edx, (void*)a.ebx, (void*)a.ecx};
    int n = 0;
    for (void* q : p) if (q && n < max) r[n++] = {q, 4};
    return n;
}
static int fp_out2(const WatcomArgs& a, PortRegion* r, int max) {   // the raw x, y out-pointers
    void* p[2] = {(void*)a.edx, (void*)a.ebx};
    int n = 0;
    for (void* q : p) if (q && n < max) r[n++] = {q, 4};
    return n;
}

PORT_FN(joy_get, get_in, 0, fp_out3, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(joy_get_prev, get_prev_in, 0, fp_out3, 0, 0x56, 0x57, 0x55, 0x89, 0xe5)
PORT_FN(joy_get_raw, get_raw_in, 0, fp_out2, 0, 0x51, 0x56, 0x57, 0x55, 0x89)
PORT_FN(joy_is_connected, is_connected_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
// (these reach the winmm joystick imports, which the session records and osreplay does not replay)
PORT_FN(joy_caps, caps_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(joy_caps_all, caps_all_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(joy_initonce, initonce_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(joy_poll, poll_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(joy_test_screen, test_screen_in, 0, 0, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(joy_get_name, get_name_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
