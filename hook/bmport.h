// bmport -- shared declarations for the hook DLL's modules.
#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

#define G(type, addr) (*(type*)(addr))

void logf(const char* fmt, ...);
// A file of the port's own (a session's, the log) by a path built the game's way: '\' or '/' between the parts; on
// Linux any letter case finds the file on disk (the platform API's path resolution). Windows: fopen itself.
#if defined(_WIN32)
#define host_fopen fopen
#else
inline FILE* host_fopen(const char* path, const char* mode) { return fopen(plat::path_resolve(path).c_str(), mode); }
#endif
int ini_int(const char* section, const char* key, int fallback);   // bmport.ini next to the exe
void ini_str(const char* section, const char* key, const char* fallback, char* out, int size);

// Replace the function at `at` (whose first bytes must be `expect`) with a jump to `to`.
bool jmp_hook(uint32_t at, const uint8_t* expect, size_t n, void* to, const char* what);
int jmp_hook_list(const uint32_t** at);   // the entries jmp_hook has patched so far

// BM95.EXE's image at 0x400000 (the hook DLL: the process's exe; the standalone exe: the one it mapped)
uint8_t* game_image();
// The start (the DLL's DllMain, the standalone exe's main) and the end; game_dir ends with a backslash. check: the
// standalone exe's --check (no session, no pacing). log_to: log there instead of game_dir\bmport.log.
bool bmport_attach(const char* game_dir, bool check, FILE* log_to);
void bmport_detach();
void log_flush();

// Point one of BM95.EXE's imports (dll!function) at a replacement; returns the original, or 0.
void* iat_patch(const char* dll, const char* function, void* replacement);
void* iat_patch_ordinal(const char* dll, int ordinal, void* replacement);   // imported by number

// display.cpp: the game's DirectDraw, presented through OpenGL (SDL's context on the platform API's SDL window) on a
// render thread.
void display_init();             // patches the imports; call before the game runs
bool display_paces();            // is the render thread pacing frames (vsync)?
void display_frame_done();       // the game finished a frame: hand it to the render thread
void display_wait_frame();       // wait until the render thread has shown it (one per refresh)
// Where the system pointer is in the game's 640x480 picture (clamped to it over the black bars);
// false when the game isn't in front or the pointer is outside its window.
bool display_pointer(int* x, int* y);
bool display_in_front();
const uint8_t* display_screen(int* w, int* h, const PALETTEENTRY** pal);   // the game's 8-bit screen         // the game's window has the focus (pads and mouse only work then)

// input.cpp: DirectInput over SDL's events (plat_user32.cpp); the mouse follows the pointer; gamepads from SDL2.
void input_init();
bool sdl_available();            // SDL2.dll (delay-loaded) is next to the game

// audio.cpp: the game's DirectSound, mixed in software and played through SDL2 audio.
void audio_init();

uint64_t frame_count();          // passes through get_input so far

// net.cpp: the game's IPX, carried over UDP.
void net_init();
void net_report();               // at exit: how the sends compared with a recording
bool net_packet_defined(const uint8_t* pkt, int len, int off);   // net_lib.h's masks: a net1 packet byte the game wrote
void net_pump();                 // read and pass on waiting datagrams (once a frame)

// session.cpp: record a run of the game and replay it, checking every frame (M2's main check).
enum SessionKind : uint8_t {
    SK_FRAME = 1, SK_TIME, SK_TICK, SK_LOCALTIME, SK_ASYNCKEY, SK_KEYSTATE,
    SK_KBD_DATA, SK_KBD_STATE, SK_MOUSE, SK_JOY_NUM, SK_JOY_CAPS, SK_JOY_POS, SK_DS_STATUS, SK_DS_POS,
    SK_NET_SOCKET, SK_NET_BIND, SK_NET_ADDR, SK_NET_WAITING, SK_NET_SEND, SK_NET_RECV, SK_KBD_ACQUIRE
};
void session_init(const char* game_dir);   // game_dir ends with a backslash
bool session_recording();
bool session_replaying();          // replaying, and still in step with the recording
// Record a value the game reads (recording), or replace it with the recorded one (replaying: returns
// true). Main thread only, outside message delivery; anything else passes through.
bool session_io(uint8_t kind, void* data, uint32_t len);
void session_frame();              // once per get_input pass
void session_exit();
void session_net_opened();
void session_diverge(const char* why);
uint8_t session_peek_kind();       // replaying: the kind of the next recorded value (0 if none, or not now)   // replaying: the game did something the recording says it didn't
void session_messages(int delta);  // +1 / -1 around the window procedure

// rw_*.cpp: the rewrites of the game's own functions (M2), one file per module, registered with
// PORT_FN (port.h) and installed by port_install_all().
long rw_map_cell_calls();
long rw_map_cell_off_grid();
