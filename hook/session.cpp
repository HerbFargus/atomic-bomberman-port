// bmport -- sessions: record a run of the game, replay it, and check every frame against the recording.
//
// M2's main check (docs/m2-scope.md): a rewrite is right when recorded sessions still replay identically.
//
// What the game reads that can differ between two runs, all on its main thread, in the order it reads it:
//   clocks      timeGetTime (GNW's clock, and so every frame's milliseconds), GetTickCount, GetLocalTime
//               (the runtime's time(); the random generator is seeded once from the clock)
//   input       the keyboard's DirectInput events (gamepad menu keys already added), the mouse state,
//               the joysticks (joyGetNumDevs/DevCaps/PosEx) and GetKeyState
// Whatever runs while Windows delivers messages is left out: inside PeekMessageA / DispatchMessageA (GNW's
// keyboard hook) and anywhere in the window procedure, which Windows also calls directly (activation is
// sent while the window is created and shown, and whether it comes depends on whether Windows lets it
// come to the front). It happens when Windows says, not when the game does, so a replay wouldn't make
// the same calls.
//   sound       DirectSound GetStatus / GetCurrentPosition (the game waits on voices and music)
//   files       the ones the game writes and reads back (options.ini, nodename.ini, the stats files, and the
//               schemes, which the editor saves): a recording snapshots them; a replay runs on a fresh copy
// Network games aren't recorded yet (stage 2.7): the recording notes it if the game opens a socket.
//
// [session] in bmport.ini:
//   record=1      record to sessions\<date-time>\ (session.bin + start\ = the files as they were)
//   play=<name>   replay sessions\<name>: input is ignored, the recorded values are handed back, every
//                 frame is compared, and the game quits when the recording ends (exit=0 keeps it running).
//                 The log ends with "IDENTICAL over N frames" or the first frame where they part.
//   rebase=1      with play= and [port] default=original: this replay's screens become the recording's (the
//                 recording is kept as session.recorded.bin), for one whose screens the original can't reproduce
//   shot=<frame>  with play=: that frame's screen to shot-<frame>.bmp
//   snapshot=<n>  with play=: the game's state every n frames to snap\\ (the fuzz's worlds; see snap_init)
//
// Each frame (one pass through get_input) records a hash of the 8-bit screen and its palette, and of the
// screen in a 4 x 4 grid of tiles (160 x 120 each) so a difference can be placed.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

enum Kind : uint8_t {                               // = SessionKind in bmport.h
    K_FRAME = SK_FRAME, K_TIME, K_TICK, K_LOCALTIME, K_ASYNCKEY, K_KEYSTATE,
    K_KBD_DATA, K_KBD_STATE, K_MOUSE, K_JOY_NUM, K_JOY_CAPS, K_JOY_POS, K_DS_STATUS, K_DS_POS,
    K_NET_SOCKET, K_NET_BIND, K_NET_ADDR, K_NET_WAITING, K_NET_SEND, K_NET_RECV, K_KBD_ACQUIRE, K_COUNT
};
static const char* k_kind_name[K_COUNT] = {
    "?", "frame", "timeGetTime", "GetTickCount", "GetLocalTime", "GetAsyncKeyState", "GetKeyState",
    "keyboard events", "keyboard state", "mouse", "joyGetNumDevs", "joyGetDevCaps", "joyGetPosEx",
    "sound status", "sound position", "socket", "bind", "socket address", "bytes waiting", "a send",
    "a datagram", "keyboard acquire"};
static const char k_magic[8] = {'B', 'M', 'S', 'E', 'S', 'S', '0', '1'};

static int g_mode;                                  // 0 off, 1 recording, 2 replaying
static DWORD g_main_tid;
static FILE* g_file;
static std::vector<uint8_t> g_play;                 // the whole recording, when replaying
static std::vector<uint8_t> g_rebased;              // [session] rebase=1: the recording with this run's frames
static size_t g_at;                                 // read position in it
static std::string g_dir;                           // the session folder (with a trailing backslash)
static std::string g_work;                          // replay: where the game's own files are redirected
static uint64_t g_frames, g_bad_frames, g_first_bad = UINT64_MAX;
static int64_t g_trace_from = -1, g_trace_to = -1;   // [session] trace=<from>-<to>: each value asked for, logged
static uint64_t g_rec_frames;                       // replay: how many frames the recording has
static bool g_diverged, g_exit_at_end = true;
static bool g_net_seen;

static int g_in_messages;                           // depth inside PeekMessageA / DispatchMessageA

void session_messages(int delta) { g_in_messages += delta; }   // the window procedure, from display.cpp

bool session_recording() { return g_mode == 1; }
bool session_replaying() { return g_mode == 2 && !g_diverged; }
static bool on_main() { return GetCurrentThreadId() == g_main_tid && !g_in_messages; }

static void finish_replay(const char* why);

// The record/replay point for every value: recording appends it; replaying overwrites it with the
// recorded one. The game's main thread only: other threads' reads (the sound timer) pass through.
bool session_io(uint8_t kind, void* data, uint32_t len) {
    if (!g_mode || g_diverged || !on_main()) return false;
    if ((int64_t)g_frames >= g_trace_from && (int64_t)g_frames <= g_trace_to)
        logf("session: trace frame %llu: %s (%u bytes)", g_frames, kind < K_COUNT ? k_kind_name[kind] : "?", len);
    if (g_mode == 1) {
        uint8_t h[5] = {kind, (uint8_t)len, (uint8_t)(len >> 8), (uint8_t)(len >> 16), (uint8_t)(len >> 24)};
        fwrite(h, 1, 5, g_file);
        fwrite(data, 1, len, g_file);
        return false;
    }
    if (g_at + 5 > g_play.size()) { finish_replay("the recording ended"); return false; }
    uint8_t k = g_play[g_at];
    uint32_t n = g_play[g_at + 1] | g_play[g_at + 2] << 8 | g_play[g_at + 3] << 16 | (uint32_t)g_play[g_at + 4] << 24;
    if (g_at + 5 + (size_t)n > g_play.size()) { finish_replay("the recording ended"); return false; }   // cut short
    if (k != kind || n != len) {
        logf("session: DIVERGED at frame %llu: the game asked for %s (%u bytes), the recording has %s (%u bytes)",
             g_frames, kind < K_COUNT ? k_kind_name[kind] : "?", len, k < K_COUNT ? k_kind_name[k] : "?", n);
        g_diverged = true;
        if (g_exit_at_end) { logf("session: quitting (exit=0 in [session] keeps the game running live)"); ExitProcess(3); }
        return false;
    }
    memcpy(data, &g_play[g_at + 5], len);
    g_at += 5 + len;
    return true;
}

// ---- frames --------------------------------------------------------------------------------------
static uint64_t hash_bytes(const uint8_t* p, size_t n, uint64_t h = 0x9e3779b97f4a7c15ull) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

struct FrameRec { uint64_t frame, all, tiles[16]; };

static FrameRec frame_hash() {
    FrameRec r = {};
    int w, h;
    const PALETTEENTRY* pal;
    const uint8_t* px = display_screen(&w, &h, &pal);
    r.frame = g_frames;
    if (!px) return r;
    uint64_t all = hash_bytes((const uint8_t*)pal, 256 * sizeof(PALETTEENTRY));
    int tw = w / 4, th = h / 4;
    for (int ty = 0; ty < 4; ty++)
        for (int tx = 0; tx < 4; tx++) {
            uint64_t t = 0x84222325cbf29ce4ull;
            for (int y = ty * th; y < (ty + 1) * th; y++) t = hash_bytes(px + y * w + tx * tw, tw, t);
            r.tiles[ty * 4 + tx] = t;
            all = (all ^ t) * 0x100000001b3ull;
        }
    r.all = all;
    return r;
}

// [session] shot=<frame>: that frame's screen to shot-<frame>.bmp in the session's folder (8-bit, its palette)
static uint64_t g_shot = UINT64_MAX;
static void shot(uint64_t frame) {
    int w = 0, h = 0;
    const PALETTEENTRY* pal = 0;
    const uint8_t* px = display_screen(&w, &h, &pal);
    if (!px || !pal) return;
    char name[64];
    sprintf(name, "shot-%llu.bmp", frame);
    FILE* f = host_fopen((g_dir + name).c_str(), "wb");
    if (!f) return;
    const uint32_t row = (uint32_t)(w + 3) & ~3u, off = 14 + 40 + 1024, size = off + row * (uint32_t)h;
    uint8_t hd[54] = {'B', 'M'};
    *(uint32_t*)(hd + 2) = size; *(uint32_t*)(hd + 10) = off; *(uint32_t*)(hd + 14) = 40;
    *(int32_t*)(hd + 18) = w; *(int32_t*)(hd + 22) = -h; *(uint16_t*)(hd + 26) = 1; *(uint16_t*)(hd + 28) = 8;
    *(uint32_t*)(hd + 34) = row * (uint32_t)h; *(uint32_t*)(hd + 46) = 256;
    fwrite(hd, 1, 54, f);
    for (int i = 0; i < 256; i++) { const uint8_t q[4] = {pal[i].peBlue, pal[i].peGreen, pal[i].peRed, 0}; fwrite(q, 1, 4, f); }
    std::vector<uint8_t> line(row, 0);
    for (int y = 0; y < h; y++) { memcpy(line.data(), px + y * w, (size_t)w); fwrite(line.data(), 1, row, f); }
    fclose(f);
    logf("session: frame %llu saved to %s", frame, name);
}

// ---- snapshots (stage 2.5's fuzz worlds) ------------------------------------------------------------------------
// [session] snapshot=<n> with play=: the game's heap is given a home at a fixed address (its VirtualAlloc'd
// regions taken from one reserved block at k_snap_base, in order), and every n frames the game's state -- the
// static data (0x458000-0x4a6200) and the heap block up to its high-water mark -- is written to
// snap\<frame>.snap in the session's folder. The fuzz maps the same block at the same address and loads one,
// so every pointer in it still points where it did: real mid-game worlds to call a function in.
static const uint32_t k_snap_base = 0x50000000, k_snap_size = 0x10000000;
static uint32_t g_snap_every, g_snap_used;
typedef LPVOID(WINAPI* VirtualAlloc_t)(LPVOID, SIZE_T, DWORD, DWORD);
typedef BOOL(WINAPI* VirtualFree_t)(LPVOID, SIZE_T, DWORD);
static VirtualAlloc_t real_VirtualAlloc;
static VirtualFree_t real_VirtualFree;
static LPVOID WINAPI snap_VirtualAlloc(LPVOID at, SIZE_T n, DWORD type, DWORD protect) {
    if (at) return real_VirtualAlloc(at, n, type, protect);    // (a commit inside one already there)
    const uint32_t size = ((uint32_t)n + 0xffff) & ~0xffffu;
    if (g_snap_used + size > k_snap_size) return 0;
    uint8_t* p = (uint8_t*)(k_snap_base + g_snap_used);
    g_snap_used += size;
    // (committed whole now, read-write: a snapshot reads the block straight through)
    return VirtualAlloc(p, size, MEM_COMMIT, protect) ? p : 0;
}
static BOOL WINAPI snap_VirtualFree(LPVOID at, SIZE_T n, DWORD type) {
    const uint32_t a = (uint32_t)at;
    if (a >= k_snap_base && a < k_snap_base + k_snap_size) return TRUE;   // (left as it is: never reused)
    return real_VirtualFree(at, n, type);
}
static void snap_init() {
    g_snap_every = (uint32_t)ini_int("session", "snapshot", 0);
    if (!g_snap_every) return;
    if (!VirtualAlloc((void*)k_snap_base, k_snap_size, MEM_RESERVE, PAGE_READWRITE)) {
        logf("session: can't reserve 0x%x for snapshots: none taken", k_snap_base);
        g_snap_every = 0;
        return;
    }
    real_VirtualAlloc = (VirtualAlloc_t)iat_patch("kernel32.dll", "VirtualAlloc", (void*)snap_VirtualAlloc);
    real_VirtualFree = (VirtualFree_t)iat_patch("kernel32.dll", "VirtualFree", (void*)snap_VirtualFree);
    CreateDirectoryA((g_dir + "snap").c_str(), 0);
    logf("session: snapshots every %u frames, the heap at 0x%x", g_snap_every, k_snap_base);
}
static void snap_take(uint64_t frame) {
    char name[64];
    sprintf(name, "snap\\%06llu.snap", frame);
    FILE* f = host_fopen((g_dir + name).c_str(), "wb");
    if (!f) return;
    const uint32_t hdr[8] = {0x50414e53, 1, (uint32_t)frame, 0x458000, 0x4a6200 - 0x458000, k_snap_base, g_snap_used, 0};
    fwrite(hdr, 4, 8, f);
    fwrite((void*)0x458000, 1, 0x4a6200 - 0x458000, f);
    fwrite((void*)k_snap_base, 1, g_snap_used, f);
    fclose(f);
}

static bool g_last_bad;
void session_frame() {
    if (!g_mode || g_diverged) return;
    if (g_frames == g_shot) shot(g_frames);
    if (g_snap_every && g_mode == 2 && g_frames && g_frames % g_snap_every == 0) snap_take(g_frames);
    FrameRec now = frame_hash();
    FrameRec rec = now;
    bool replayed = session_io(K_FRAME, &rec, sizeof rec);
    if (replayed && !g_rebased.empty()) memcpy(&g_rebased[g_at - sizeof now], &now, sizeof now);
    const bool bad = replayed && rec.all != now.all;
    if (replayed && bad != g_last_bad && g_first_bad != UINT64_MAX && g_bad_frames < 1000)
        logf("session: frame %llu %s", g_frames, bad ? "differs again" : "matches again");
    g_last_bad = bad;
    if (bad) {
        g_bad_frames++;
        if (g_first_bad == UINT64_MAX) {
            g_first_bad = g_frames;
            char tiles[64] = "";
            for (int i = 0; i < 16; i++)
                if (rec.tiles[i] != now.tiles[i]) sprintf(tiles + strlen(tiles), "%s(%d,%d)", *tiles ? " " : "", i % 4, i / 4);
            logf("session: frame %llu DIFFERS from the recording (%s)", g_frames,
                 *tiles ? (std::string("tiles ") + tiles).c_str() : "the palette");
        }
    }
    g_frames++;
    if (g_mode == 1 && (g_frames & 255) == 0) fflush(g_file);
}

// ---- the end of a replay -------------------------------------------------------------------------
static void finish_replay(const char* why) {
    if (g_diverged) return;
    g_diverged = true;                                  // from here the game runs live
    // rebase: this run's frames become the recording's (the recording itself kept as session.recorded.bin) --
    // for a recording whose screens the replay can't reproduce on the original code (input the recorder misses)
    if (!g_rebased.empty()) {
        const std::string bin = g_dir + "session.bin", kept = g_dir + "session.recorded.bin";
        if (GetFileAttributesA(kept.c_str()) == INVALID_FILE_ATTRIBUTES) CopyFileA(bin.c_str(), kept.c_str(), TRUE);
        if (FILE* f = host_fopen(bin.c_str(), "wb")) {
            fwrite(g_rebased.data(), 1, g_rebased.size(), f);
            fclose(f);
            logf("session: REBASED %s on this run's %llu frames (%llu differed from the recording; it is kept as "
                 "session.recorded.bin)", g_dir.c_str(), g_frames, g_bad_frames);
        }
    }
    if (g_bad_frames)
        logf("session: replay of %s finished (%s): %llu frames, %llu DIFFERENT, the first at frame %llu",
             g_dir.c_str(), why, g_frames, g_bad_frames, g_first_bad);
    else
        logf("session: replay of %s finished (%s): IDENTICAL over all %llu frames", g_dir.c_str(), why, g_frames);
    if (g_exit_at_end) {
        logf("session: quitting (exit=0 in [session] keeps the game running)");
        ExitProcess(g_bad_frames ? 2 : 0);
    }
}

void session_exit() {
    if (g_mode == 1 && g_file) {
        fclose(g_file);
        g_file = 0;
        logf("session: recorded %llu frames to %s%s", g_frames, g_dir.c_str(),
             g_net_seen ? " (with a network game: not replayable yet)" : "");
    } else if (g_mode == 2 && !g_diverged) {
        if (g_frames == g_rec_frames) {               // quit where the recording did
            g_exit_at_end = false;                    // (already exiting)
            finish_replay("the game quit where the recording did");
        } else {
            logf("session: the game quit at frame %llu of the replay, but the recording has %llu frames: DIFFERENT",
                 g_frames, g_rec_frames);
        }
    }
}

void session_net_opened() {
    if (g_mode && !g_net_seen) {
        g_net_seen = true;
        logf("session: the game started network play: its socket calls are %s (net.cpp)",
             g_mode == 1 ? "recorded" : "answered from the recording, nothing sent");
    }
}

uint8_t session_peek_kind() {
    if (g_mode != 2 || g_diverged || !on_main() || g_at + 5 > g_play.size()) return 0;
    return g_play[g_at];
}

// A replay where the game does something the recording doesn't have (net.cpp: a datagram sent with
// different bytes): it parts there, like a value asked for out of turn.
void session_diverge(const char* why) {
    if (g_mode != 2 || g_diverged) return;
    logf("session: DIVERGED at frame %llu: %s", g_frames, why);
    g_diverged = true;
    if (g_exit_at_end) { logf("session: quitting (exit=0 in [session] keeps the game running live)"); ExitProcess(3); }
}

// ---- the clocks and keys ---------------------------------------------------------------------------
typedef DWORD(WINAPI* timeGetTime_t)();
static timeGetTime_t real_timeGetTime;
static DWORD WINAPI my_timeGetTime() {
    DWORD v = real_timeGetTime();
    session_io(K_TIME, &v, sizeof v);
    return v;
}
typedef DWORD(WINAPI* GetTickCount_t)();
static GetTickCount_t real_GetTickCount;
static DWORD WINAPI my_GetTickCount() {
    DWORD v = real_GetTickCount();
    session_io(K_TICK, &v, sizeof v);
    return v;
}
typedef void(WINAPI* GetLocalTime_t)(LPSYSTEMTIME);
static GetLocalTime_t real_GetLocalTime;
static void WINAPI my_GetLocalTime(LPSYSTEMTIME t) {
    real_GetLocalTime(t);
    session_io(K_LOCALTIME, t, sizeof *t);
}
typedef SHORT(WINAPI* KeyState_t)(int);
static KeyState_t real_GetKeyState;
static SHORT WINAPI my_GetKeyState(int vk) {
    SHORT v = session_replaying() && on_main() ? 0 : real_GetKeyState(vk);
    session_io(K_KEYSTATE, &v, sizeof v);
    return v;
}

typedef BOOL(WINAPI* PeekMessageA_t)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageA_t real_PeekMessageA;
static BOOL WINAPI my_PeekMessageA(LPMSG m, HWND w, UINT a, UINT b, UINT f) {
    g_in_messages++;
    BOOL r = real_PeekMessageA(m, w, a, b, f);
    g_in_messages--;
    return r;
}
typedef LRESULT(WINAPI* DispatchMessageA_t)(const MSG*);
static DispatchMessageA_t real_DispatchMessageA;
static LRESULT WINAPI my_DispatchMessageA(const MSG* m) {
    g_in_messages++;
    LRESULT r = real_DispatchMessageA(m);
    g_in_messages--;
    return r;
}

// ---- the game's own files ------------------------------------------------------------------------
// The files the game writes and reads back. A recording keeps them as they were at the start; a replay
// redirects them to a fresh copy of that, so it starts where the recording did and changes nothing real.
static const char* k_own_files[] = {"options.ini", "nodename.ini", "bmstats.dat", "bmstats.txt", "critlog.txt",
                                    "netstats.txt", "sound.ini"};
static std::string g_game_dir;

static const char* own_file(const char* path) {
    if (!path) return 0;
    const char* base = path;
    for (const char* c = path; *c; c++) if (*c == '\\' || *c == '/' || *c == ':') base = c + 1;
    for (const char* f : k_own_files) if (!_stricmp(base, f)) return f;
    return 0;
}
// The schemes too (DATA\SCHEMES\*.SCH): the scheme editor saves them. A recording keeps the folder as it was in
// start\schemes\; a replay runs on a fresh copy of that (an older recording without one: of the install's), and
// every path whose name ends ".sch" -- the picker's "*.SCH" listing too -- goes there.
static bool is_scheme(const char* base) {
    const size_t n = strlen(base);
    return n >= 4 && !_stricmp(base + n - 4, ".sch");
}
static std::string redirect(const char* path) {
    if (!session_replaying() || !path) return std::string(path ? path : "");
    if (const char* f = own_file(path)) return g_work + f;
    const char* base = path;
    for (const char* c = path; *c; c++) if (*c == '\\' || *c == '/' || *c == ':') base = c + 1;
    if (is_scheme(base)) return g_work + "schemes\\" + base;
    return std::string(path);
}
// every *.SCH of one folder into another (emptied first)
static void copy_schemes(const std::string& from, const std::string& to) {
    CreateDirectoryA(to.c_str(), 0);
    WIN32_FIND_DATAA d;
    HANDLE h = FindFirstFileA((to + "*.*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileA((to + d.cFileName).c_str());
        while (FindNextFileA(h, &d));
        FindClose(h);
    }
    h = FindFirstFileA((from + "*.SCH").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do CopyFileA((from + d.cFileName).c_str(), (to + d.cFileName).c_str(), FALSE);
    while (FindNextFileA(h, &d));
    FindClose(h);
}

typedef HANDLE(WINAPI* CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static CreateFileA_t real_CreateFileA;
static HANDLE WINAPI my_CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c, DWORD f, HANDLE t) {
    return real_CreateFileA(redirect(p).c_str(), a, s, sa, c, f, t);
}
typedef HANDLE(WINAPI* FindFirstFileA_t)(LPCSTR, LPWIN32_FIND_DATAA);
static FindFirstFileA_t real_FindFirstFileA;
static HANDLE WINAPI my_FindFirstFileA(LPCSTR p, LPWIN32_FIND_DATAA d) { return real_FindFirstFileA(redirect(p).c_str(), d); }
typedef DWORD(WINAPI* GetFileAttributesA_t)(LPCSTR);
static GetFileAttributesA_t real_GetFileAttributesA;
static DWORD WINAPI my_GetFileAttributesA(LPCSTR p) { return real_GetFileAttributesA(redirect(p).c_str()); }
typedef BOOL(WINAPI* DeleteFileA_t)(LPCSTR);
static DeleteFileA_t real_DeleteFileA;
static BOOL WINAPI my_DeleteFileA(LPCSTR p) { return real_DeleteFileA(redirect(p).c_str()); }

// ---- setup ---------------------------------------------------------------------------------------
static bool read_all(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = host_fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? n : 0);
    bool ok = n <= 0 || fread(out.data(), 1, n, f) == (size_t)n;
    fclose(f);
    return ok;
}

void session_init(const char* game_dir) {
    g_main_tid = GetCurrentThreadId();
    g_game_dir = game_dir;
    char play[MAX_PATH] = "";
    ini_str("session", "play", "", play, sizeof play);
    bool record = ini_int("session", "record", 0) != 0;
    g_exit_at_end = ini_int("session", "exit", 1) != 0;
    g_shot = (uint64_t)ini_int("session", "shot", -1);
    {
        char tr[32];
        ini_str("session", "trace", "", tr, sizeof tr);
        if (tr[0] && sscanf(tr, "%lld-%lld", &g_trace_from, &g_trace_to) != 2) g_trace_from = g_trace_to = -1;
    }
    if (!*play && !record) return;

    std::string sessions = g_game_dir + "sessions\\";
    CreateDirectoryA(sessions.c_str(), 0);
    if (*play) {
        g_dir = sessions + play + "\\";
        if (!read_all(g_dir + "session.bin", g_play) || g_play.size() < 8 || memcmp(g_play.data(), k_magic, 8)) {
            logf("session: can't replay %s (no session.bin, or not one of ours)", g_dir.c_str());
            return;
        }
        g_at = 8;
        if (ini_int("session", "rebase", 0) != 0) g_rebased = g_play;
        for (size_t at = 8; at + 5 <= g_play.size();) {   // count the recorded frames
            uint32_t n = g_play[at + 1] | g_play[at + 2] << 8 | g_play[at + 3] << 16 | (uint32_t)g_play[at + 4] << 24;
            if (at + 5 + (size_t)n > g_play.size()) break;
            if (g_play[at] == K_FRAME) g_rec_frames++;
            at += 5 + n;
        }
        // the game's own files: a fresh copy of the recording's start
        g_work = g_dir + "replay-work\\";
        CreateDirectoryA(g_work.c_str(), 0);
        for (const char* f : k_own_files) {
            DeleteFileA((g_work + f).c_str());
            CopyFileA((g_dir + "start\\" + f).c_str(), (g_work + f).c_str(), FALSE);
        }
        const bool kept = GetFileAttributesA((g_dir + "start\\schemes").c_str()) != INVALID_FILE_ATTRIBUTES;
        copy_schemes(kept ? g_dir + "start\\schemes\\" : g_game_dir + "DATA\\SCHEMES\\", g_work + "schemes\\");
        g_mode = 2;
        logf("session: REPLAYING %s (%llu frames, %zu bytes); real input is ignored", g_dir.c_str(), g_rec_frames,
             g_play.size());
    } else {
        SYSTEMTIME t; GetLocalTime(&t);
        char name[64];
        sprintf(name, "%04d%02d%02d-%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        g_dir = sessions + name + "\\";
        CreateDirectoryA(g_dir.c_str(), 0);
        CreateDirectoryA((g_dir + "start").c_str(), 0);
        for (const char* f : k_own_files) CopyFileA((g_game_dir + f).c_str(), (g_dir + "start\\" + f).c_str(), FALSE);
        copy_schemes(g_game_dir + "DATA\\SCHEMES\\", g_dir + "start\\schemes\\");
        g_file = host_fopen((g_dir + "session.bin").c_str(), "wb");
        if (!g_file) { logf("session: can't write to %s", g_dir.c_str()); return; }
        fwrite(k_magic, 1, 8, g_file);
        g_mode = 1;
        logf("session: RECORDING to %s", g_dir.c_str());
    }
    real_timeGetTime = (timeGetTime_t)iat_patch("winmm.dll", "timeGetTime", (void*)my_timeGetTime);
    real_GetTickCount = (GetTickCount_t)iat_patch("kernel32.dll", "GetTickCount", (void*)my_GetTickCount);
    real_GetLocalTime = (GetLocalTime_t)iat_patch("kernel32.dll", "GetLocalTime", (void*)my_GetLocalTime);
    real_PeekMessageA = (PeekMessageA_t)iat_patch("user32.dll", "PeekMessageA", (void*)my_PeekMessageA);
    real_DispatchMessageA = (DispatchMessageA_t)iat_patch("user32.dll", "DispatchMessageA", (void*)my_DispatchMessageA);
    real_GetKeyState = (KeyState_t)iat_patch("user32.dll", "GetKeyState", (void*)my_GetKeyState);
    real_CreateFileA = (CreateFileA_t)iat_patch("kernel32.dll", "CreateFileA", (void*)my_CreateFileA);
    real_FindFirstFileA = (FindFirstFileA_t)iat_patch("kernel32.dll", "FindFirstFileA", (void*)my_FindFirstFileA);
    real_GetFileAttributesA = (GetFileAttributesA_t)iat_patch("kernel32.dll", "GetFileAttributesA", (void*)my_GetFileAttributesA);
    real_DeleteFileA = (DeleteFileA_t)iat_patch("kernel32.dll", "DeleteFileA", (void*)my_DeleteFileA);
    if (g_mode == 2) snap_init();
    if (!real_timeGetTime || !real_GetTickCount || !real_GetLocalTime || !real_PeekMessageA || !real_DispatchMessageA ||
        !real_GetKeyState ||
        !real_CreateFileA || !real_FindFirstFileA || !real_GetFileAttributesA || !real_DeleteFileA)
        logf("session: some of the game's imports couldn't be redirected: this %s won't be reliable",
             g_mode == 1 ? "recording" : "replay");
}
