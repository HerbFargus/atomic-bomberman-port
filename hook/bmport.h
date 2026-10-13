// bmport -- shared declarations for the hook DLL's modules.
#pragma once
#include <windows.h>
#include <stdint.h>

#define G(type, addr) (*(type*)(addr))

void logf(const char* fmt, ...);
int ini_int(const char* section, const char* key, int fallback);   // bmport.ini next to the exe

// Replace the function at `at` (whose first bytes must be `expect`) with a jump to `to`.
bool jmp_hook(uint32_t at, const uint8_t* expect, size_t n, void* to, const char* what);

// Point one of BM95.EXE's imports (dll!function) at a replacement; returns the original, or 0.
void* iat_patch(const char* dll, const char* function, void* replacement);

// display.cpp: the game's DirectDraw, presented through OpenGL on a render thread.
void display_init();             // patches the imports; call before the game runs
bool display_paces();            // is the render thread pacing frames (vsync)?
void display_frame_done();       // the game finished a frame: hand it to the render thread
void display_wait_frame();       // wait until the render thread has shown it (one per refresh)
// Where the Windows pointer is in the game's 640x480 picture (clamped to it over the black bars);
// false when the game isn't in front or the pointer is outside its window.
bool display_pointer(int* x, int* y);

// input.cpp: the mouse follows the Windows pointer; gamepads come from SDL2.
void input_init();

uint64_t frame_count();          // passes through get_input so far
