// bmport -- the display: the game's DirectDraw, served from memory and presented through OpenGL.
//
// BM95.EXE draws through GNW's svga layer (the one Fallout uses): it creates a topmost popup window the
// size of the screen, takes the display exclusively at 640x480 with 8-bit colour, and copies dirty
// rectangles into the single primary surface with Lock/Unlock. Palette fades call SetEntries in loops
// of their own. The whole DirectDraw API it uses is:
//   IDirectDraw         CreatePalette, CreateSurface, SetCooperativeLevel, SetDisplayMode,
//                       RestoreDisplayMode, Release
//   IDirectDrawSurface  Lock, Unlock, SetPalette, GetPixelFormat, Restore (16-bit modes only: unused)
//   IDirectDrawPalette  GetEntries, SetEntries
//
// Here DirectDrawCreate hands out objects that keep the screen in memory (8-bit pixels + palette) and
// never touch the display mode. The window is the platform API's (stage 2.8b4, plat_user32.cpp: an SDL window
// behind a fake HWND); display.cpp asks for an ordinary resizable one instead of the popup (Alt+Enter: borderless
// fullscreen), and a render thread owns an OpenGL context on it (SDL's): each time the game hands it a frame it
// converts it through the palette, scales it to the window (aspect kept, sharp-bilinear so pixels stay
// crisp at any size) and presents with vsync.
//
// The game hands over a frame at each get_input (the end of every loop pass, see frame pacing in
// bmport.cpp), on every palette change, and on an Unlock when nothing else has for 40 ms (loops that
// draw without get_input). Pacing then waits for the frame to be shown, so the game runs at the
// display's refresh rate.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "plat.h"
#include <ddraw.h>
#include <stdio.h>
#include <string.h>
#include "SDL.h"
#include "SDL_opengl.h"

// ---- the screen: what the game draws into, and the copy the render thread shows ------------------
static int g_w = 640, g_h = 480;
static uint8_t* g_pixels;                     // the primary surface the game locks: g_w * g_h bytes
static PALETTEENTRY g_pal[256];

static SRWLOCK g_lock = SRWLOCK_INIT;         // guards the hand-over below
static CONDITION_VARIABLE g_shown_cv = CONDITION_VARIABLE_INIT;
static uint8_t* g_frame;                      // the last frame handed over
static PALETTEENTRY g_frame_pal[256];
static uint64_t g_frame_seq, g_shown_seq;     // handed over / on screen
static HANDLE g_new_frame;                    // auto-reset: the render thread has work
static ULONGLONG g_last_handover;
static volatile bool g_render_ok, g_vsync_ok;

static RECT picture(int cw, int ch);

static void hand_over() {
    if (!g_pixels) return;
    AcquireSRWLockExclusive(&g_lock);
    memcpy(g_frame, g_pixels, (size_t)g_w * g_h);
    memcpy(g_frame_pal, g_pal, sizeof g_pal);
    g_frame_seq++;
    ReleaseSRWLockExclusive(&g_lock);
    g_last_handover = GetTickCount64();
    SetEvent(g_new_frame);
}

bool display_paces() { return g_render_ok && g_vsync_ok; }

const uint8_t* display_screen(int* w, int* h, const PALETTEENTRY** pal) {
    *w = g_w; *h = g_h; *pal = g_pal;
    return g_pixels;
}

void display_frame_done() { hand_over(); }

void display_wait_frame() {
    AcquireSRWLockExclusive(&g_lock);
    uint64_t want = g_frame_seq;
    while (g_shown_seq < want)
        if (!SleepConditionVariableSRW(&g_shown_cv, &g_lock, 100, 0)) break;   // never hang the game
    ReleaseSRWLockExclusive(&g_lock);
}

// ---- DirectDraw, from memory ---------------------------------------------------------------------
static void unsupported(const char* what) {
    static const char* seen[64]; static int n;
    for (int i = 0; i < n; i++) if (seen[i] == what) return;
    if (n < 64) seen[n++] = what;
    logf("display: the game called %s, which isn't emulated", what);
}
#define NOPE(name) { unsupported(name); return DDERR_UNSUPPORTED; }

struct Palette : IDirectDrawPalette {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDWORD c) override { *c = DDPCAPS_8BIT | DDPCAPS_ALLOW256; return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetEntries(DWORD, DWORD start, DWORD n, LPPALETTEENTRY out) override {
        if (start > 256 || n > 256 - start) return DDERR_INVALIDPARAMS;
        memcpy(out, g_pal + start, n * sizeof *out);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) override NOPE("IDirectDrawPalette::Initialize")
    HRESULT STDMETHODCALLTYPE SetEntries(DWORD, DWORD start, DWORD n, LPPALETTEENTRY in) override {
        if (start > 256 || n > 256 - start) return DDERR_INVALIDPARAMS;
        memcpy(g_pal + start, in, n * sizeof *in);
        hand_over();                               // fades change only the palette
        return DD_OK;
    }
};
static Palette g_palette;

struct Surface : IDirectDrawSurface {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE AddAttachedSurface(LPDIRECTDRAWSURFACE) override NOPE("IDirectDrawSurface::AddAttachedSurface")
    HRESULT STDMETHODCALLTYPE AddOverlayDirtyRect(LPRECT) override NOPE("IDirectDrawSurface::AddOverlayDirtyRect")
    HRESULT STDMETHODCALLTYPE Blt(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDBLTFX) override NOPE("IDirectDrawSurface::Blt")
    HRESULT STDMETHODCALLTYPE BltBatch(LPDDBLTBATCH, DWORD, DWORD) override NOPE("IDirectDrawSurface::BltBatch")
    HRESULT STDMETHODCALLTYPE BltFast(DWORD, DWORD, LPDIRECTDRAWSURFACE, LPRECT, DWORD) override NOPE("IDirectDrawSurface::BltFast")
    HRESULT STDMETHODCALLTYPE DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE) override NOPE("IDirectDrawSurface::DeleteAttachedSurface")
    HRESULT STDMETHODCALLTYPE EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK) override NOPE("IDirectDrawSurface::EnumAttachedSurfaces")
    HRESULT STDMETHODCALLTYPE EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) override NOPE("IDirectDrawSurface::EnumOverlayZOrders")
    HRESULT STDMETHODCALLTYPE Flip(LPDIRECTDRAWSURFACE, DWORD) override { hand_over(); return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetAttachedSurface(LPDDSCAPS, LPDIRECTDRAWSURFACE*) override NOPE("IDirectDrawSurface::GetAttachedSurface")
    HRESULT STDMETHODCALLTYPE GetBltStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDSCAPS c) override { c->dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY; return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetClipper(LPDIRECTDRAWCLIPPER*) override NOPE("IDirectDrawSurface::GetClipper")
    HRESULT STDMETHODCALLTYPE GetColorKey(DWORD, LPDDCOLORKEY) override { return DDERR_NOCOLORKEY; }
    HRESULT STDMETHODCALLTYPE GetDC(HDC*) override NOPE("IDirectDrawSurface::GetDC")
    HRESULT STDMETHODCALLTYPE GetFlipStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetOverlayPosition(LPLONG, LPLONG) override NOPE("IDirectDrawSurface::GetOverlayPosition")
    HRESULT STDMETHODCALLTYPE GetPalette(LPDIRECTDRAWPALETTE* p) override { *p = &g_palette; return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(LPDDPIXELFORMAT pf) override {
        memset(pf, 0, sizeof *pf);
        pf->dwSize = sizeof *pf;
        pf->dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        pf->dwRGBBitCount = 8;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceDesc(LPDDSURFACEDESC d) override { describe(d); return DD_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, LPDDSURFACEDESC) override NOPE("IDirectDrawSurface::Initialize")
    HRESULT STDMETHODCALLTYPE IsLost() override { return DD_OK; }               // nothing is ever lost
    HRESULT STDMETHODCALLTYPE Lock(LPRECT r, LPDDSURFACEDESC d, DWORD, HANDLE) override {
        describe(d);
        if (r) d->lpSurface = g_pixels + r->top * g_w + r->left;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC) override NOPE("IDirectDrawSurface::ReleaseDC")
    HRESULT STDMETHODCALLTYPE Restore() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetClipper(LPDIRECTDRAWCLIPPER) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetColorKey(DWORD, LPDDCOLORKEY) override NOPE("IDirectDrawSurface::SetColorKey")
    HRESULT STDMETHODCALLTYPE SetOverlayPosition(LONG, LONG) override NOPE("IDirectDrawSurface::SetOverlayPosition")
    HRESULT STDMETHODCALLTYPE SetPalette(LPDIRECTDRAWPALETTE) override { return DD_OK; }   // there is one palette
    HRESULT STDMETHODCALLTYPE Unlock(LPVOID) override {
        if (GetTickCount64() - g_last_handover > 40) hand_over();   // a loop that never reaches get_input
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX) override NOPE("IDirectDrawSurface::UpdateOverlay")
    HRESULT STDMETHODCALLTYPE UpdateOverlayDisplay(DWORD) override NOPE("IDirectDrawSurface::UpdateOverlayDisplay")
    HRESULT STDMETHODCALLTYPE UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE) override NOPE("IDirectDrawSurface::UpdateOverlayZOrder")

    static void describe(LPDDSURFACEDESC d) {
        DWORD size = d->dwSize ? d->dwSize : sizeof *d;
        memset(d, 0, size);
        d->dwSize = size;
        d->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_LPSURFACE;
        d->dwWidth = g_w; d->dwHeight = g_h; d->lPitch = g_w;
        d->lpSurface = g_pixels;
        d->ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_SYSTEMMEMORY;
        d->ddpfPixelFormat.dwSize = sizeof d->ddpfPixelFormat;
        d->ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        d->ddpfPixelFormat.dwRGBBitCount = 8;
    }
};
static Surface g_surface;

static void alloc_screen(int w, int h) {
    if (g_pixels && w == g_w && h == g_h) return;
    AcquireSRWLockExclusive(&g_lock);
    free(g_pixels); free(g_frame);
    g_w = w; g_h = h;
    g_pixels = (uint8_t*)calloc((size_t)w * h, 1);
    g_frame = (uint8_t*)calloc((size_t)w * h, 1);
    ReleaseSRWLockExclusive(&g_lock);
}

struct DirectDraw : IDirectDraw {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* o) override { *o = 0; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 0; }
    HRESULT STDMETHODCALLTYPE Compact() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE CreateClipper(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*) override NOPE("IDirectDraw::CreateClipper")
    HRESULT STDMETHODCALLTYPE CreatePalette(DWORD, LPPALETTEENTRY in, LPDIRECTDRAWPALETTE* out, IUnknown*) override {
        if (in) memcpy(g_pal, in, sizeof g_pal);
        *out = &g_palette;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateSurface(LPDDSURFACEDESC d, LPDIRECTDRAWSURFACE* out, IUnknown*) override {
        if (!(d->dwFlags & DDSD_CAPS) || !(d->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE)) {
            unsupported("IDirectDraw::CreateSurface (not the primary)");
            return DDERR_UNSUPPORTED;
        }
        alloc_screen(g_w, g_h);
        *out = &g_surface;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override NOPE("IDirectDraw::DuplicateSurface")
    HRESULT STDMETHODCALLTYPE EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) override NOPE("IDirectDraw::EnumDisplayModes")
    HRESULT STDMETHODCALLTYPE EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override NOPE("IDirectDraw::EnumSurfaces")
    HRESULT STDMETHODCALLTYPE FlipToGDISurface() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDCAPS, LPDDCAPS) override NOPE("IDirectDraw::GetCaps")
    HRESULT STDMETHODCALLTYPE GetDisplayMode(LPDDSURFACEDESC d) override { Surface::describe(d); return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetFourCCCodes(LPDWORD, LPDWORD) override NOPE("IDirectDraw::GetFourCCCodes")
    HRESULT STDMETHODCALLTYPE GetGDISurface(LPDIRECTDRAWSURFACE*) override NOPE("IDirectDraw::GetGDISurface")
    HRESULT STDMETHODCALLTYPE GetMonitorFrequency(LPDWORD f) override { *f = 60; return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetScanLine(LPDWORD) override NOPE("IDirectDraw::GetScanLine")
    HRESULT STDMETHODCALLTYPE GetVerticalBlankStatus(LPBOOL b) override { *b = TRUE; return DD_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(GUID*) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE RestoreDisplayMode() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetDisplayMode(DWORD w, DWORD h, DWORD bpp) override {
        logf("display: the game asks for %lux%lu with %lu-bit colour", w, h, bpp);
        if (bpp != 8) { unsupported("IDirectDraw::SetDisplayMode (not 8-bit)"); return DDERR_UNSUPPORTEDMODE; }
        alloc_screen((int)w, (int)h);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE WaitForVerticalBlank(DWORD, HANDLE) override { return DD_OK; }
};
static DirectDraw g_ddraw;

static HRESULT WINAPI my_DirectDrawCreate(GUID*, LPDIRECTDRAW* out, IUnknown*) {
    logf("display: DirectDrawCreate -> the in-memory screen");
    *out = &g_ddraw;
    return DD_OK;
}

// ---- OpenGL --------------------------------------------------------------------------------------
// The SDL window the platform API made for the game (plat_user32.cpp) and an OpenGL context on it (SDL's): made on
// the main thread with the window, then handed to the render thread, the only one that uses it.
static SDL_Window* g_window;
static SDL_GLContext g_gl;

// (GLchar and the GL 2 constants: SDL_opengl.h's glext part)
static GLuint(APIENTRY* glCreateShader_)(GLenum);
static void(APIENTRY* glShaderSource_)(GLuint, GLsizei, const GLchar* const*, const GLint*);
static void(APIENTRY* glCompileShader_)(GLuint);
static void(APIENTRY* glGetShaderiv_)(GLuint, GLenum, GLint*);
static void(APIENTRY* glGetShaderInfoLog_)(GLuint, GLsizei, GLsizei*, GLchar*);
static GLuint(APIENTRY* glCreateProgram_)();
static void(APIENTRY* glAttachShader_)(GLuint, GLuint);
static void(APIENTRY* glLinkProgram_)(GLuint);
static void(APIENTRY* glGetProgramiv_)(GLuint, GLenum, GLint*);
static void(APIENTRY* glUseProgram_)(GLuint);
static GLint(APIENTRY* glGetUniformLocation_)(GLuint, const GLchar*);
static void(APIENTRY* glUniform2f_)(GLint, GLfloat, GLfloat);
static void(APIENTRY* glUniform1i_)(GLint, GLint);

template <class F> static bool gl_proc(F& f, const char* name) {
    f = (F)SDL_GL_GetProcAddress(name);
    return f != 0;
}

// Sharp bilinear: within a texel the colour is flat, and only the band where two texels meet on screen
// (at most one screen pixel wide) blends -- crisp pixels at any scale, without nearest-neighbour's
// uneven widths at non-integer sizes.
static const char* k_vs =
    "void main() { gl_TexCoord[0] = gl_MultiTexCoord0; gl_Position = gl_Vertex; }\n";
static const char* k_fs =
    "uniform sampler2D tex; uniform vec2 tex_size; uniform vec2 out_size;\n"
    "void main() {\n"
    "  vec2 texel = gl_TexCoord[0].xy * tex_size;\n"
    "  vec2 scale = max(out_size / tex_size, vec2(1.0));\n"
    "  vec2 range = 0.5 - 0.5 / scale;\n"
    "  vec2 d = fract(texel) - 0.5;\n"
    "  vec2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "  gl_FragColor = texture2D(tex, (floor(texel) + f) / tex_size);\n"
    "}\n";

static GLuint compile(GLenum kind, const char* src) {
    GLuint s = glCreateShader_(kind);
    glShaderSource_(s, 1, &src, 0);
    glCompileShader_(s);
    GLint ok = 0;
    glGetShaderiv_(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char msg[1024] = ""; glGetShaderInfoLog_(s, sizeof msg, 0, msg);
        logf("display: shader failed to compile: %s", msg);
        return 0;
    }
    return s;
}

static DWORD WINAPI render_thread(LPVOID) {
    if (SDL_GL_MakeCurrent(g_window, g_gl) != 0) {
        logf("display: the OpenGL context won't go current on the render thread (%s): the game will show nothing",
             SDL_GetError());
        return 1;
    }
    logf("display: OpenGL %s on %s", (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER));

    GLuint prog = 0;
    GLint u_tex = -1, u_tex_size = -1, u_out_size = -1;
    if (gl_proc(glCreateShader_, "glCreateShader") && gl_proc(glShaderSource_, "glShaderSource") &&
        gl_proc(glCompileShader_, "glCompileShader") && gl_proc(glGetShaderiv_, "glGetShaderiv") &&
        gl_proc(glGetShaderInfoLog_, "glGetShaderInfoLog") && gl_proc(glCreateProgram_, "glCreateProgram") &&
        gl_proc(glAttachShader_, "glAttachShader") && gl_proc(glLinkProgram_, "glLinkProgram") &&
        gl_proc(glGetProgramiv_, "glGetProgramiv") && gl_proc(glUseProgram_, "glUseProgram") &&
        gl_proc(glGetUniformLocation_, "glGetUniformLocation") && gl_proc(glUniform2f_, "glUniform2f") &&
        gl_proc(glUniform1i_, "glUniform1i")) {
        GLuint vs = compile(GL_VERTEX_SHADER, k_vs), fs = compile(GL_FRAGMENT_SHADER, k_fs);
        if (vs && fs) {
            prog = glCreateProgram_();
            glAttachShader_(prog, vs); glAttachShader_(prog, fs);
            glLinkProgram_(prog);
            GLint ok = 0; glGetProgramiv_(prog, GL_LINK_STATUS, &ok);
            if (!ok) { logf("display: shader failed to link; plain bilinear instead"); prog = 0; }
            else {
                u_tex = glGetUniformLocation_(prog, "tex");
                u_tex_size = glGetUniformLocation_(prog, "tex_size");
                u_out_size = glGetUniformLocation_(prog, "out_size");
            }
        }
    }
    g_vsync_ok = SDL_GL_SetSwapInterval(1) == 0 && SDL_GL_GetSwapInterval() == 1;
    logf("display: %s scaling, vsync %s", prog ? "sharp-bilinear" : "bilinear", g_vsync_ok ? "on" : "unavailable");

    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glEnable(GL_TEXTURE_2D);
    int tw = 0, th = 0;
    uint32_t* bgra = 0;
    uint32_t lut[256];
    g_render_ok = true;

    ULONGLONG rate_start = GetTickCount64();
    int rate_frames = 0;
    for (;;) {
        WaitForSingleObject(g_new_frame, 100);    // also redraws a paused game when the window changes
        AcquireSRWLockShared(&g_lock);
        uint64_t seq = g_frame_seq;
        int w = g_w, h = g_h;
        if (w != tw || h != th) {
            free(bgra);
            bgra = (uint32_t*)malloc((size_t)w * h * 4);
        }
        for (int i = 0; i < 256; i++)
            lut[i] = 0xff000000u | g_frame_pal[i].peRed << 16 | g_frame_pal[i].peGreen << 8 | g_frame_pal[i].peBlue;
        if (g_frame)
            for (int i = 0, n = w * h; i < n; i++) bgra[i] = lut[g_frame[i]];
        ReleaseSRWLockShared(&g_lock);
        if (!g_frame) continue;

        if (w != tw || h != th) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, bgra);
            tw = w; th = h;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA_EXT, GL_UNSIGNED_BYTE, bgra);
        }

        int cw = 0, ch = 0;
        SDL_GL_GetDrawableSize(g_window, &cw, &ch);   // (pixels: more than the window's size on high-DPI Wayland)
        if (cw <= 0) cw = 1;
        if (ch <= 0) ch = 1;
        // the largest 4:3 (the game's own aspect) rectangle that fits, centred
        RECT v = picture(cw, ch);
        int vw = v.right - v.left, vh = v.bottom - v.top;
        glViewport(0, 0, cw, ch);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glViewport(v.left, ch - v.bottom, vw, vh);
        if (prog) {
            glUseProgram_(prog);
            glUniform1i_(u_tex, 0);
            glUniform2f_(u_tex_size, (float)w, (float)h);
            glUniform2f_(u_out_size, (float)vw, (float)vh);
        }
        glBegin(GL_QUADS);                         // the texture's first row is the top of the screen
        glTexCoord2f(0, 1); glVertex2f(-1, -1);
        glTexCoord2f(1, 1); glVertex2f(1, -1);
        glTexCoord2f(1, 0); glVertex2f(1, 1);
        glTexCoord2f(0, 0); glVertex2f(-1, 1);
        glEnd();
        SDL_GL_SwapWindow(g_window);               // with vsync: returns at the next refresh

        AcquireSRWLockExclusive(&g_lock);
        g_shown_seq = seq;
        ReleaseSRWLockExclusive(&g_lock);
        WakeAllConditionVariable(&g_shown_cv);

        // vsync that doesn't block (some drivers, some windowed modes) would let the game run unpaced:
        // fall back to the timer in that case
        rate_frames++;
        ULONGLONG now = GetTickCount64();
        if (now - rate_start >= 2000) {
            double rate = rate_frames * 1000.0 / (now - rate_start);
            if (g_vsync_ok && rate > 400) {
                g_vsync_ok = false;
                logf("display: presenting at %.0f/s, so vsync isn't blocking: pacing falls back to the timer", rate);
            }
            rate_start = now; rate_frames = 0;
        }
    }
}

// ---- the window ----------------------------------------------------------------------------------
// The window is the platform API's (an SDL window behind a fake HWND); display.cpp sizes it, puts its OpenGL on
// it, and subclasses its procedure (plat::window_set_proc) for the fullscreen key, the cursor and the focus.
static plat::HWND g_hwnd;

// the 4:3 picture inside a client area of cw x ch
static RECT picture(int cw, int ch) {
    int vw = cw, vh = cw * g_h / g_w;
    if (vh > ch) { vh = ch; vw = ch * g_w / g_h; }
    RECT r = {(cw - vw) / 2, (ch - vh) / 2, (cw - vw) / 2 + vw, (ch - vh) / 2 + vh};
    return r;
}

bool display_in_front() { return g_hwnd && plat::window_focused(g_hwnd); }

// the pointer in the window (window coordinates) and the window's size, when it is over the window in front
static bool pointer_in_client(int* x, int* y, int* cw, int* ch) {
    if (!display_in_front() || !plat::mouse_position(g_hwnd, x, y)) return false;
    SDL_GetWindowSize(g_window, cw, ch);
    return *x >= 0 && *y >= 0 && *x < *cw && *y < *ch;
}

bool display_pointer(int* x, int* y) {
    int px, py, cw, ch;
    if (!pointer_in_client(&px, &py, &cw, &ch)) return false;
    RECT v = picture(cw, ch);
    int gx = (int)((px - v.left) * (int64_t)g_w / (v.right - v.left));
    int gy = (int)((py - v.top) * (int64_t)g_h / (v.bottom - v.top));
    *x = gx < 0 ? 0 : gx >= g_w ? g_w - 1 : gx;
    *y = gy < 0 ? 0 : gy >= g_h ? g_h - 1 : gy;
    return true;
}

static plat::WNDPROC g_game_wndproc;
static bool g_fullscreen;

// Alt+Enter: borderless fullscreen on the window's monitor (SDL's "fullscreen desktop"), and back to the window as
// it was. On the main thread (the window procedure's).
static void set_fullscreen(bool on) {
    if (on == g_fullscreen) return;
    if (SDL_SetWindowFullscreen(g_window, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
        logf("display: fullscreen %s failed: %s", on ? "on" : "off", SDL_GetError());
        return;
    }
    g_fullscreen = on;
    SetEvent(g_new_frame);
}

static plat::LRESULT PLAT_API wndproc_inner(plat::HWND w, plat::UINT msg, plat::WPARAM wp, plat::LPARAM lp);
// Everything the window procedure does happens when the window system says, so a session leaves it out.
static plat::LRESULT PLAT_API wndproc(plat::HWND w, plat::UINT msg, plat::WPARAM wp, plat::LPARAM lp) {
    session_messages(1);
    plat::LRESULT r = wndproc_inner(w, msg, wp, lp);
    session_messages(-1);
    return r;
}

static plat::LRESULT PLAT_API wndproc_inner(plat::HWND w, plat::UINT msg, plat::WPARAM wp, plat::LPARAM lp) {
    switch (msg) {
    case plat::PLAT_WM_SYSKEYDOWN:
        if (wp == plat::PLAT_VK_RETURN && (lp & (1 << 29))) {      // Alt+Enter
            if (!(lp & (1 << 30))) set_fullscreen(!g_fullscreen);   // (not again on the key's auto-repeat)
            return 0;
        }
        break;
    case plat::PLAT_WM_SYSCHAR:
        if (wp == plat::PLAT_VK_RETURN) return 0;
        break;
    case plat::PLAT_WM_ERASEBKGND:
        return 1;                                    // OpenGL covers the client area
    case plat::PLAT_WM_ACTIVATEAPP:
        // A replay keeps focus changes from the game: GNW's handling of them (letting go of the input
        // devices, taking them back, reading the lock keys) makes calls the recording was made without, and
        // whether the window is in front during a replay is up to whatever else is running.
        if (session_replaying()) return 0;
        // GNW stops the whole game while its window isn't in front (0x45c4e0 = 0): in a network game
        // that froze a player who switched away, and the host's relaying with them. It still does its
        // own switching out (lets go of the keyboard, unhooks it); then the game is set running again.
        if (!wp) {
            plat::LRESULT r = plat::CallWindowProcA(g_game_wndproc, w, msg, wp, lp);
            G(int, 0x45c4e0) = 1;
            return r;
        }
        break;
    case plat::PLAT_WM_SETCURSOR:
        // the game draws its own cursor over the picture; over the black bars the system arrow shows
        if ((lp & 0xffff) == plat::PLAT_HTCLIENT) {
            int px, py, cw, ch;
            bool over = false;
            if (pointer_in_client(&px, &py, &cw, &ch)) {
                RECT v = picture(cw, ch);
                over = px >= v.left && px < v.right && py >= v.top && py < v.bottom;
            }
            plat::SetCursor(over ? 0 : plat::LoadCursorA(0, (const char*)(uintptr_t)plat::PLAT_IDC_ARROW));
            return 1;
        }
        return plat::DefWindowProcA(w, msg, wp, lp);
    case plat::PLAT_WM_SIZE:
    case plat::PLAT_WM_MOVE:
        SetEvent(g_new_frame);
        break;
    }
    return plat::CallWindowProcA(g_game_wndproc, w, msg, wp, lp);
}

// The game asks for a topmost popup the size of the screen; it gets an ordinary resizable window, the largest whole
// multiple of its 640x480 that fits the monitor's work area, frame included, with an OpenGL context for the
// render thread.
typedef plat::HWND(PLAT_API* CreateWindowExA_t)(plat::DWORD, plat::LPCSTR, plat::LPCSTR, plat::DWORD, int, int, int,
                                                int, plat::HWND, plat::HMENU, plat::HINSTANCE, void*);
static CreateWindowExA_t real_CreateWindowExA;

static int fit_scale(const SDL_Rect& work, int top, int left, int bottom, int right) {
    int k = 1;
    for (int t = 2; t < 16; t++) {
        if (640 * t + left + right > work.w || 480 * t + top + bottom > work.h) break;
        k = t;
    }
    return k;
}

static plat::HWND PLAT_API my_CreateWindowExA(plat::DWORD ex, plat::LPCSTR cls, plat::LPCSTR title, plat::DWORD style,
                                              int x, int y, int w, int h, plat::HWND parent, plat::HMENU menu,
                                              plat::HINSTANCE inst, void* param) {
    if (g_hwnd || parent || !plat::video_init())
        return real_CreateWindowExA(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    // a first guess (the primary monitor, a typical frame), then exactly (the monitor it opened on, its frame)
    SDL_Rect work = {0, 0, 640, 480};
    SDL_GetDisplayUsableBounds(0, &work);
    int k = fit_scale(work, 40, 8, 8, 8);
    const plat::DWORD windowed = plat::PLAT_WS_OVERLAPPEDWINDOW | plat::PLAT_WS_VISIBLE;
    plat::window_use_opengl(true);
    plat::HWND hwnd = real_CreateWindowExA(0, cls, title, windowed, plat::PLAT_CW_USEDEFAULT, plat::PLAT_CW_USEDEFAULT,
                                           640 * k, 480 * k, parent, menu, inst, param);
    plat::window_use_opengl(false);
    if (!hwnd) return hwnd;
    g_window = plat::window_sdl(hwnd);
    int top = 0, left = 0, bottom = 0, right = 0;
    int display = SDL_GetWindowDisplayIndex(g_window);
    if (display < 0) display = 0;
    if (SDL_GetDisplayUsableBounds(display, &work) == 0 &&
        SDL_GetWindowBordersSize(g_window, &top, &left, &bottom, &right) == 0) {
        const int exact = fit_scale(work, top, left, bottom, right);
        if (exact != k) {
            k = exact;
            SDL_SetWindowSize(g_window, 640 * k, 480 * k);
            SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED_DISPLAY(display), SDL_WINDOWPOS_CENTERED_DISPLAY(display));
            plat::pump_events();                    // (its exposure merges into the window's first paint)
        }
    }
    logf("display: the game's window is %dx%d (%dx the game's 640x480), was a %dx%d topmost popup", 640 * k, 480 * k, k,
         w, h);
    g_hwnd = hwnd;
    g_game_wndproc = plat::window_set_proc(hwnd, wndproc);
    g_gl = SDL_GL_CreateContext(g_window);
    if (!g_gl) {
        logf("display: no OpenGL context (%s): the game will show nothing", SDL_GetError());
    } else {
        SDL_GL_MakeCurrent(g_window, 0);             // the render thread takes it
        CloseHandle(CreateThread(0, 0, render_thread, 0, 0, 0));
    }
    if (ini_int("display", "fullscreen", 0)) set_fullscreen(true);
    return hwnd;
}

void display_init() {
    g_new_frame = CreateEventA(0, FALSE, FALSE, 0);
    bool ok = iat_patch("ddraw.dll", "DirectDrawCreate", (void*)my_DirectDrawCreate) != 0;
    real_CreateWindowExA = (CreateWindowExA_t)iat_patch("user32.dll", "CreateWindowExA", (void*)my_CreateWindowExA);
    if (!ok || !real_CreateWindowExA)
        logf("display: couldn't patch the game's imports (ddraw %d, CreateWindowExA %d)", ok, real_CreateWindowExA != 0);
    else
        logf("display: DirectDraw and CreateWindowExA redirected (the window: SDL, through the platform API)");
}
