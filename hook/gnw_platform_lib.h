// gnw_platform_lib.h -- shared description of GNW95's platform layer (stage 2.8): the Win32 / DirectDraw /
// DirectInput code under Interplay's GNW library -- input set-up and teardown, the Windows message pump, the
// keyboard hook, the multimedia-timer resolution, the DirectInput mouse and keyboard devices, the window, the
// video mode, the DirectDraw object / primary surface / palette, the four show-rect blitters and the window
// procedure -- so every transcription of these 39 functions uses the same names. Stand-alone (no other *_lib.h
// needed); it reuses the address names of hook/game_globals.inc where one exists.
//
// THE FUNCTIONS (address, real end). Two transcription agents, split as at the bottom ("SPLIT").
//   input     gnw_input_init 0x43a400 (0x43a4cf), gnw_input_exit 0x43a4d0 (0x43a507), gnw_set_focus_func 0x43adc0
//             (0x43adc6), gnw_build_normalized_keys 0x43ae28 (0x43b42f), gnw_input_activate 0x43b430 (0x43b44a),
//             gnw_hook_input 0x43b44c (0x43b4ac), gnw_set_timer_resolution 0x43b518 (0x43b546) + ITS TAIL
//             0x43b4ac..0x43b509 (see SPLIT BODIES), gnw_keyboard_hook 0x43b548 (0x43b5ec), gnw_process_messages
//             0x43b5ec (0x43b6d9), gnw_wait_while_inactive 0x43b7d8 (0x43b81d).
//   dinput    gnw_dinput_init 0x444760 (0x4447d5), gnw_dinput_exit 0x4447d8 (0x444845), gnw_mouse_device_acquire
//             0x444848, gnw_mouse_device_unacquire 0x444874, gnw_mouse_read 0x44489c, gnw_keyboard_device_acquire
//             0x444908, gnw_keyboard_device_unacquire 0x444934, gnw_keyboard_device_reset 0x44495c,
//             gnw_keyboard_read_event 0x4449b0, gnw_dinput_mouse_init 0x444a68, gnw_mouse_device_free 0x444ae8,
//             gnw_dinput_keyboard_init 0x444b14, gnw_keyboard_device_free 0x444bd0 (ends 0x444bfc).
//   window    gnw_win_set_minimized_title 0x43e5cc (0x43e63f), gnw_create_window 0x442f78 (0x442fea),
//             gnw_window_proc 0x443e3c (0x443f63).
//   video     gnw_mode_640x480x8 0x442e24 (0x442e36), gnw_get_start_mode 0x442eb8 (ONE byte: `ret`),
//             gnw_set_video_mode 0x442ecc (0x442f68), gnw_init_mode 0x442f68 (0x442f75), gnw_get_shift_for_bit_mask
//             0x442fec (0x443035), gnw_dd_init 0x443038 (0x443249), gnw_dd_exit 0x44324c (0x4432b1),
//             gnw_dd_set_palette 0x443608 (0x44372b), gnw_dd_get_palette 0x44372c (0x4438ef), gnw_show_rect_8
//             0x4438f0 (0x4439ba), gnw_show_rect_8to16 0x4439dc (0x443ae2), gnw_show_rect_8to16_stack 0x443ae4
//             (0x443b22), gnw_show_rect_8to16_key 0x443b50 (0x443c68).
//   HIDDEN FUNCTIONS (no name in game_api.h; ALL DEAD: no call, no jump, no pointer anywhere in the image):
//     0x43adc8 `mov eax, [0x45c3c8]; ret`  = get focus func      0x43add0 `mov [0x45c3c4], eax; ret` = set idle func
//     0x43add8 `mov eax, [0x45c3c4]; ret`  = get idle func       (all three inside gnw_set_focus_func's 0x20 bytes)
//     0x43b50c `xor eax, eax; call gnw_hook_input; xor eax, eax; lea eax, [eax]` and FALLS INTO
//              gnw_set_timer_resolution(0) at 0x43b518 (= GNW95_input_exit without a ret of its own).
//     0x442e1c `mov eax, -1; ret` (after gnw_mode_320x400x8).
//     0x442ea4 (init_vesa_mode(?, w = EDX, h = EBX, half = ECX)): ECX != 0 -> EAX -1, and FALLS INTO 0x442eb8 (the
//              `ret` of gnw_get_start_mode); else jmp gnw_set_video_mode(EDX, EBX, 8).
//     0x442ebc `mov [0x45c4c4], eax; ret` = set the update-palette callback; 0x442ec4 `mov eax, [0x45c4c4]; ret` = get.
//              (So gnw_update_palette_func 0x45c4c4 is never set: the callback calls in gnw_dd_set_palette are dead.)
//     0x443b24 (eax = u16* dst, edx = u8* src, ebx = n, cl = key): the keyed 8->16 row converter (skips pixels ==
//              key); twin of gnw_convert_8to16_row 0x4439bc (named, not in this list; also uncalled).
//   NEIGHBOURS, NOT IN THIS LIST: gnw_win95_input_init 0x43ade0 (DEAD), gnw_clear_time_stamps 0x43b6dc,
//     gnw_keyboard_event 0x43b700 (rewritten, rw_gnw_kb.cpp), gnw_mode_320x200x8 / 320x240x8 / 320x400x8 /
//     640x480x16 / 640x400x8 / 800x600x8 / 1024x768x8 / 1280x1024x8 (all dead: only 0x442e24 is ever handed to
//     gnw_win_init), gnw_dd_set_palette_entry 0x4432b4 / _in_range 0x4433ac / gnw_dd_get_palette_entry 0x4434f0,
//     gnw_convert_8to16_row 0x4439bc, gnw_winmain 0x443c70, gnw_register_class 0x443d58, gnw_check_windows_version
//     0x443dc8, 0x443e34 (`jmp gnw_win_exit`, winmain's signal handler).
//   SPLIT BODIES: gnw_set_timer_resolution = 0x43b518..0x43b546 (entry, the timeGetDevCaps call, the failure
//     return) + 0x43b4ac..0x43b4f0 (caps OK: the period, timeBeginPeriod, return 0; reached by `je 0x43b4ac`) +
//     0x43b4f1..0x43b508 (on == 0: timeEndPeriod, return 0; reached by `je 0x43b4f1`). Both tails pop the 8-byte
//     TIMECAPS frame and the four saved registers of 0x43b518's prologue. remaining.py-style sizes are wrong here.
//   No x87, no MMX, no inline jump table in any of the 39 (every switch is a compare chain). x87/MMX ranges: NONE.
//
// IMAGE / FILE OFFSETS (checked against the PE headers): the sections are NOT laid out 1:1. BEGTEXT va 0x401000 ->
//   file 0x400 (offset = va - 0x400c00); DGROUP va 0x458000 -> file 0x57400 (offset = va - 0x400c00, the same delta);
//   .bss 0x45e000.. has no file data (zero at start); .idata 0x4a7000 -> file 0x5c600.
//
// CODE STYLE: optimised library code (no frames; each function pushes exactly the registers it uses, apart from its
//   register arguments). All watcall unless noted. The exceptions: gnw_keyboard_hook (Windows HOOKPROC, __stdcall,
//   3 stack args, `ret 0xc`), gnw_window_proc (WNDPROC, __stdcall, 4 stack args, `ret 0x10`), gnw_show_rect_8 /
//   _8to16 / _8to16_stack (__cdecl, 9 stack args, caller pops) and gnw_show_rect_8to16_key (__cdecl, 10 stack args).
//   The port's WATCOM_ENTRY thunk keeps every register but EAX, so register leftovers other than EAX (e.g. the ECX
//   that gnw_keyboard_hook / the show-rects clobber) are not reproduced -- and needn't be. EAX at return is given
//   per function below.
//
// THE OUTSIDE WORLD
//  WIN32 IMPORTS: every one is called `call cs:[IAT slot]` (stdcall, callee pops) -- NOT through an import thunk --
//   except DirectDrawCreate / DirectInputCreateA, which are called through their thunks (`call 0x457dea` =
//   game::DirectDrawCreate_addr, `jmp [0x4a74b4]`; `call 0x457de4` = game::DirectInputCreateA_addr, `jmp [0x4a74a4]`).
//   A rewrite calls each import the way the original does: through the IAT slot, reading the slot AT CALL TIME
//   (gnwp_iat_call below / iat_* macros), or through the two thunks (game::*_addr cast to an __stdcall pointer).
//   That way it reaches whatever the port put in the slot:
//     slot      import (DLL)                  used by                          the port's replacement
//     0x4a7144  CallNextHookEx (USER32)       gnw_keyboard_hook                -
//     0x4a7148  CreateWindowExA (USER32)      gnw_create_window                display.cpp my_CreateWindowExA (windowed
//                                                                              4:3 window, subclasses the proc, starts
//                                                                              the OpenGL thread)
//     0x4a714c  DefWindowProcA (USER32)       gnw_window_proc                  -
//     0x4a7150  DispatchMessageA (USER32)     gnw_process_messages             session.cpp my_DispatchMessageA
//     0x4a7154  GetAsyncKeyState (USER32)     gnw_keyboard_hook                -
//     0x4a715c  GetSystemMetrics (USER32)     gnw_create_window                -
//     0x4a7160  GetUpdateRect (USER32)        gnw_window_proc                  -
//     0x4a7170  PeekMessageA (USER32)         gnw_process_messages             session.cpp my_PeekMessageA
//     0x4a7178  SetCursor (USER32)            gnw_window_proc                  input.cpp my_SetCursor (does nothing)
//     0x4a717c  SetFocus (USER32)             gnw_create_window                -
//     0x4a7180  SetWindowTextA (USER32)       gnw_win_set_minimized_title      -
//     0x4a7184  SetWindowsHookExA (USER32)    gnw_hook_input                   -
//     0x4a718c  TranslateMessage (USER32)     gnw_process_messages             -
//     0x4a7190  UnhookWindowsHookEx (USER32)  gnw_hook_input                   -
//     0x4a7194  UpdateWindow (USER32)         gnw_create_window                -
//     0x4a71d0  timeBeginPeriod (WINMM)       gnw_set_timer_resolution         -
//     0x4a71d4  timeEndPeriod (WINMM)         gnw_set_timer_resolution         -
//     0x4a71d8  timeGetDevCaps (WINMM)        gnw_set_timer_resolution         -
//     0x4a71dc  timeGetTime (WINMM)           gnw_process_messages             session.cpp my_timeGetTime (RECORDED /
//                                                                              replayed); osreplay.cpp in shadow checks
//     0x4a726c  CreateMutexA (KERNEL32)       gnw_win_set_minimized_title      net.cpp my_CreateMutexA (per-process
//                                                                              name, SetLastError(0): copies coexist)
//     0x4a7284  GetLastError (KERNEL32)       gnw_win_set_minimized_title      osreplay.cpp in shadow checks
//     0x4a74b4  DirectDrawCreate (DDRAW)      gnw_dd_init (thunk 0x457dea)     display.cpp my_DirectDrawCreate (the
//                                                                              in-memory screen; see COM below)
//     0x4a74a4  DirectInputCreateA (DINPUT)   gnw_dinput_init (thunk 0x457de4) bmport.dll's own export (input.cpp:
//                                                                              the real DirectInput, but the system
//                                                                              mouse is input.cpp's Mouse and the
//                                                                              keyboard is wrapped + recorded)
//   (USER32 is imported twice; iat_patch patches every matching slot, the ones above are the slots THIS code uses.)
//   game_api.h has thunk names only for CreateMutexA (0x457d42), GetLastError (0x457dcc), DirectInputCreateA
//   (0x457de4) and DirectDrawCreate (0x457dea); the user32 / winmm calls have no game:: name -- use the slots.
//  COM: every DirectX call is `mov reg, [obj]; push args...; push obj; call [reg + off]` (stdcall, `this` first,
//   callee pops). A rewrite calls through the object's vtable exactly so (gnwp_com_call below). The objects are the
//   port's: display.cpp DirectDraw / Surface / Palette (every method the game uses exists: SetCooperativeLevel,
//   SetDisplayMode, CreateSurface, CreatePalette, RestoreDisplayMode, Release; Lock, Unlock, Restore, SetPalette,
//   GetPixelFormat; GetEntries, SetEntries -- all return DD_OK; 16-bit SetDisplayMode -> DDERR_UNSUPPORTEDMODE) and
//   input.cpp DirectInput (forwards to the real one; CreateDevice(GUID_SysMouse) -> its Mouse, GUID_SysKeyboard -> the
//   recording Keyboard wrapper). Methods used (vtable byte offset):
//     IDirectDraw         +0x08 Release()  +0x14 CreatePalette(flags, entries, &pal, outer)  +0x18 CreateSurface(&desc,
//                         &surf, outer)  +0x4c RestoreDisplayMode()  +0x50 SetCooperativeLevel(hwnd, flags)
//                         +0x54 SetDisplayMode(w, h, bpp)   (DirectDraw 1: three arguments)
//     IDirectDrawSurface  +0x08 Release()  +0x54 GetPixelFormat(&pf)  +0x64 Lock(rect, &desc, flags, event)
//                         +0x6c Restore()  +0x7c SetPalette(pal)  +0x80 Unlock(ptr)
//     IDirectDrawPalette  +0x08 Release()  +0x10 GetEntries(flags, start, n, out)  +0x18 SetEntries(flags, start, n, in)
//     IDirectInputA       +0x08 Release()  +0x0c CreateDevice(&guid, &dev, outer)
//     IDirectInputDeviceA +0x08 Release()  +0x18 SetProperty(guid, &prop)  +0x1c Acquire()  +0x20 Unacquire()
//                         +0x24 GetDeviceState(n, out)  +0x28 GetDeviceData(stride, out, &count, flags)
//                         +0x2c SetDataFormat(&fmt)  +0x34 SetCooperativeLevel(hwnd, flags)
//  THE SESSION RECORDER (session.cpp / input.cpp) records, per call and in order: timeGetTime (session K_TIME), the
//   keyboard's Acquire (SK_KBD_ACQUIRE), GetDeviceState (SK_KBD_STATE), GetDeviceData (SK_KBD_DATA), the mouse's
//   GetDeviceState (SK_MOUSE). A rewrite must make EXACTLY the original's calls of these, in the original's order and
//   number (e.g. gnw_keyboard_read_event Acquires on EVERY call, even when its buffer still has events; process_
//   messages calls timeGetTime once per active pass, after draining the events), or every recorded session desyncs.
//   Messages: display.cpp's wndproc wraps everything the window procedure does in session_messages(+1/-1) (not
//   recorded: it happens when Windows says).
//  WINDOW PROCEDURE SUBCLASSING: the class "GNW95 Class" is registered (gnw_register_class, through display.cpp's
//   my_RegisterClassA) with lpfnWndProc = 0x443e3c; my_CreateWindowExA replaces it on the window with display.cpp's
//   wndproc (SetWindowLongPtrA) and keeps g_game_wndproc = 0x443e3c, which it calls with CallWindowProcA for every
//   message it doesn't swallow (Alt+Enter, WM_ERASEBKGND, EVERY WM_SETCURSOR -- so the game's never sees one -- and
//   WM_ACTIVATEAPP while replaying; a deactivating WM_ACTIVATEAPP is passed on and then gnw_program_active is forced back to 1). A rewrite
//   installed by PORT_FN at 0x443e3c is therefore reached through that CallWindowProcA (the jmp at 0x443e3c).
//  FRAME PACING: bmport.cpp hooks gnw_get_input's first 6 bytes (0x43a508: `push edx; call 0x43b5ec`) unless
//   gnw_get_input is in `new` mode (rw_gnw_input.cpp's get_input_ calls frame_pace() itself, then
//   watcall(game::gnw_process_messages_addr)). Either way the pump is reached by CALLING 0x43b5ec, so a PORT_FN
//   rewrite of gnw_process_messages (which patches 0x43b5ec itself, prologue 53 51 52 56 57) is entered through its
//   jmp; the two patches don't overlap. Don't call frame_pace from the rewrite: gnw_process_messages also runs from
//   gnw_wait_while_inactive and from 0x433c1f (inside gnw_kb_close's range), and the frame must be paced once per
//   get_input. frame_pace sets gnw_program_active = 1 before every pump, so in the port the inactive branches
//   (gnw_wait_while_inactive's loop, process_messages' skipped keyboard, the show-rects' early return) are only
//   reached between a WM_ACTIVATEAPP(0) and display.cpp's reset.
//
// WHAT IT IS
//  - Start-up (from gnw_win_init 0x43c150; graf_init calls gnw_win_init(EAX gnw_mode_640x480x8, EDX gnw_dd_exit
//    (unused: gnw_win_init stores 0x44324c itself), EBX flags 0)):
//    gnw_get_start_mode(); mode function 0x442e24 -> gnw_init_mode(640, 480) -> gnw_set_video_mode(640, 480, 8) ->
//    gnw_create_window (the topmost popup) + gnw_dd_init (DirectDraw, exclusive full screen, 640x480x8, the primary
//    surface, a grey-ramp palette) + the screen rect and the blit pointers; gnw_dd_exit stored at 0x4a3990 as the
//    video exit; later gnw_input_init(flags & 0x200 = 0) -> gnw_dinput_init (DirectInput + mouse + keyboard devices),
//    gnw_kb_init, gnw_mouse_init, timer resolution on, input activated, gnw_build_normalized_keys, time stamps
//    cleared, the GNW input globals initialised. game_init_timing: gnw_win_set_minimized_title("Atomic Bomberman")
//    (the single-instance mutex + the window text) and gnw_set_focus_func(match_net_abort 0x4108e1).
//  - Every frame: gnw_get_input -> gnw_process_messages (keyboard events from DirectInput -> gnw_keyboard_event,
//    synthetic key repeats from the time stamps, then the Windows message loop -> gnw_window_proc). The screen reaches
//    DirectDraw through gnw_scr_blit / gnw_mouse_blit (0x4a3c08 / 0x49d7fc / 0x49d7f8: the show-rects), which Lock
//    the primary surface, copy a rectangle of an 8-bit buffer into it (8-bit: gnw_buf_to_buf; 16-bit: through
//    gnw_rgb16_table) and Unlock. gnw_mouse_read (from gnw_mouse_info / gnw_mouse_get_raw) reads the mouse.
//  - Palette: gnw_set_system_palette -> gnw_dd_set_palette (6-bit RGB x 256 -> SetEntries; 16-bit modes: the 16-bit
//    colour table + a full refresh). gnw_dd_get_palette is only used by gnw_dd_init's re-init path.
//  - Focus: WM_ACTIVATEAPP -> gnw_program_active = wParam; gnw_input_activate(1 / 0) (keyboard acquire + hook, mouse
//    acquire / their reverse). gnw_get_input calls gnw_wait_while_inactive when gnw_program_active == 0: the focus
//    func(0), pump until active (idle func each pass), focus func(1). The focus func is match_net_abort (in a network
//    game: ESC to the others + match state, 10 services).
//  - Exit: gnw_win_exit -> the video exit (gnw_dd_exit) and gnw_input_exit (unhook, timer off, mouse / kb close,
//    gnw_dinput_exit, the ticker list freed).
//
// GLOBALS (macros below; [D] = DGROUP data with an initial value, [B] = .bss, 0 at start)
//   gnw_idle_func         0x45c3c4 u32 [D 0]   called each pass of the inactive wait (never set: setter 0x43add0 dead)
//   gnw_focus_func        0x45c3c8 u32 [D 0]   focus-change callback (EAX 0 = losing, 1 = back); match_net_abort
//   gnw_key_repeat_rate   0x45c3cc u32 [D 80]  ms between repeats once repeating (count != 0)
//   gnw_key_repeat_delay  0x45c3d0 u32 [D 500] ms before the first repeat (count == 0)
//                         (0x45c3cc / 0x45c3d0 have setters/getters at 0x43ada0..0x43adbc inside gnw_ticks_since's range)
//   gnw_input_hooked      0x45c3d4 i32 [D 0]   gnw_hook_input's current state (compared with its argument)
//   gnw_timer_period      0x45c3d8 u32 [D 0]   the period given to timeBeginPeriod (timeEndPeriod uses it)
//   gnw_ddraw             0x45c4b0 u32 [D 0]   IDirectDraw*
//   gnw_dd_surface        0x45c4b4 u32 [D 0]   IDirectDrawSurface* (the primary; Lock / Unlock / SetPalette / Release)
//   gnw_dd_surface2       0x45c4b8 u32 [D 0]   copy of gnw_dd_surface (gnw_dd_init) -- Restore is called on THIS one
//   gnw_dd_palette        0x45c4bc u32 [D 0]   IDirectDrawPalette* (0 in 16-bit modes: gnw_dd_init clears it)
//   gnw_update_palette_func 0x45c4c4 u32 [D 0] called after a palette change if != 0 (never set: DEAD paths)
//   gnw_hwnd              0x45c4d0 u32 [D 0]   the window (sound_lib.h names it snd_game_hwnd)
//   gnw_hinstance         0x45c4d4 u32 [D 0]   set by gnw_winmain
//   gnw_program_active    0x45c4e0 i32 [D 0]   "in front": WM_ACTIVATEAPP's wParam AS IS (winmain sets 1; the port holds 1)
//   gnw_already_running   0x45c460 i32 [D 0]   1 when CreateMutexA left a non-zero GetLastError
//   gnw_mutex             0x45c464 u32 [D -1]  the "title" mutex (gnw_win_set_minimized_title, only while -1)
//   gnw_direct_input      0x45c514 u32 [D 0]   IDirectInputA*
//   gnw_mouse_device      0x45c518 u32 [D 0]   IDirectInputDeviceA* (mouse)
//   gnw_keyboard_device   0x45c51c u32 [D 0]   IDirectInputDeviceA* (keyboard)
//   gnw_kb_event_index    0x45c520 i32 [D 0]   next unread event in gnw_kb_event_buf (SIGNED compares)
//   gnw_kb_event_count    0x45c524 i32 [D 0]   events in gnw_kb_event_buf
//   gnw_mouse_blit_trans  0x49d7f8 u32 [B]     keyed screen blit (__cdecl, 10 args): 0 (8-bit) / show_rect_8to16_key
//   gnw_mouse_blit        0x49d7fc u32 [B]     plain blit for the cursor (__cdecl, 9): show_rect_8 / show_rect_8to16
//   gnw_norm_keys         0x4a2cb0 u8[256] [B] DirectInput scan code -> GNW scan code (gnw_build_normalized_keys; read
//                                              by gnw_keyboard_event). See THE NORMALIZED KEY TABLE.
//   gnw_kb_layout         0x4a2ca4 u32 [B]     keyboard layout (0 English, 1 French, 2 German, 3 Italian, 4 Spanish)
//   gnw_key_stamps        0x4a2db0 {u32 time; u16 count; u16 pad}[256] [B]: per GNW-table INDEX = raw DIK code
//                                              (time -1 = up). gnw_keyboard_event: down -> time = gnw_get_time(),
//                                              count = 0; up -> time = -1. process_messages repeats from them.
//   gnw_kb_hook_handle    0x4a3790 u32 [B]     SetWindowsHookExA's result (0 on NT: see gnw_hook_input)
//   gnw_using_msec_timer  0x4a3794 u32 [B]     gnw_input_init's argument (flags & 0x200: 0 in this game); write-only
//   gnw_scr_rect          0x4a3be0 i32[4] [B]  screen rect {0, 0, w - 1, h - 1} (gnw_set_video_mode)
//   gnw_scr_blit          0x4a3c08 u32 [B]     window blit (__cdecl, 9): show_rect_8 / show_rect_8to16_stack
//   gnw_blue_mask 0x4a3bf0, gnw_green_mask 0x4a3bf4, gnw_red_mask 0x4a3bf8 (u32 [B]): 16-bit pixel format masks
//   gnw_blue_shift 0x4a3bfc, gnw_red_shift 0x4a3c00, gnw_green_shift 0x4a3c04 (i32 [B]): highest bit of the mask - 7
//                                              (negative = shift right): the shift that puts an 8-bit channel there
//   gnw_rgb16_table       0x4a39e0 u16[256] [B] 8-bit index -> 16-bit pixel (gnw_dd_set_palette's 16-bit path)
//   gnw_palette_cache     0x4a3c10 u8[768] [B] gnw_dd_get_palette's result (6-bit RGB)
//   gnw_title             0x4a3d10 char[256] [B] window title / mutex name (CreateWindowExA's window name)
//   gnw_kb_event_buf      0x4a3ea0 {u32 ofs, data, time, seq}[32] [B] DirectInput keyboard events (DIDEVICEOBJECTDATA)
//   gnw_input_init also writes rw_gnw_input.cpp's globals: gnw_bk_list 0x4a37a8, gnw_inbuf_in 0x4a37c0, gnw_inbuf_out
//   0x4a37b8, gnw_input_mouse_x / _y 0x4a37a0 / 0x4a37a4, gnw_bk_disabled 0x4a37c4, gnw_game_paused 0x4a37ac,
//   gnw_pause_key 0x4a37b4, gnw_pause_win_func 0x4a37bc, gnw_screendump_func 0x4a3798, gnw_screendump_key 0x4a37b0.
//   Data the code points at: 0x45ada0 "GNW95 Class" (CreateWindowExA's class; register_class uses its own copy at
//   0x45adb8), 0x45cfb0 GUID_SysMouse, 0x45cfc0 GUID_SysKeyboard, 0x456b00 c_dfDIMouse (DIDATAFORMAT: 0x18, 0x10,
//   DIDF_RELAXIS, 0x10 bytes, 7 objects @0x456a90), 0x457b20 c_dfDIKeyboard (0x18, 0x10, 2, 0x100 bytes, 256 objects
//   @0x456b20) -- the last four are in BEGTEXT.
//
// THE NORMALIZED KEY TABLE (gnw_build_normalized_keys; one byte store per entry, straight-line code)
//   layout L = gnw_kb_layout (read once; written back unchanged at the end). Entries NOT in the lists below are NOT
//   WRITTEN (they keep what was there: 0 from .bss): 0x00, 0x54..0x56 (0x56 = the '<>' key of European keyboards!),
//   0x59..0x63, 0x67..0x6f, 0x71..0x78, 0x7a, 0x7c, 0x7e..0x8c, 0x8e, 0x8f, 0x98..0x9b, 0x9e..0xb2, 0xb4, 0xb6,
//   0xb9..0xc6, 0xca, 0xcc, 0xce, 0xd4..0xda, 0xde..0xff.
//   Fixed (every layout): identity for 0x01..0x0b, 0x0e, 0x0f, 0x12..0x14, 0x16..0x19, 0x1c, 0x1d, 0x1f..0x26, 0x2a,
//   0x2d..0x31, 0x36..0x53, 0x57, 0x58, 0x9c, 0x9d, 0xb5, 0xb8, 0xc7..0xc9, 0xcb, 0xcd, 0xcf..0xd3; 0xb7 (SysRq) ->
//   0x54; 0xff ("no key") for 0x64..0x66, 0x70, 0x79, 0x7b, 0x7d, 0x8d, 0x90..0x97, 0xb3, 0xdb..0xdd.
//   By layout -- four groups: L == 0 (US), L == 1 (French AZERTY), L == 3 or 4 (Italian / Spanish), ANY OTHER value
//   (2 = German QWERTZ, and also 5, -1, ...): see gnwp_norm_keys_fixed / gnwp_norm_keys_by_layout below (generated by
//   running the original code for L = 0..5; 3 == 4 and 2 == 5 in every entry).
//
// FUNCTIONS (args: watcall EAX, EDX, EBX, ECX; [] = outside call; EAX at return)
// ---- input ----
//   gnw_input_init(flags) -> EDX = flags; r = [gnw_dinput_init]() (EAX flags) != 1 -> EAX -1. [gnw_kb_init]() (EAX 1,
//     EDX flags) == -1 -> -1. [gnw_mouse_init]() (EAX kb_init's) == -1 -> -1. (inlined GNW95_input_init:)
//     gnw_set_timer_resolution(1) == -1 -> -1; gnw_input_activate(1); gnw_build_normalized_keys();
//     [gnw_clear_time_stamps](). Then, in this order: gnw_using_msec_timer = flags; gnw_bk_list = 0; gnw_inbuf_in = 0;
//     gnw_inbuf_out = -1; gnw_input_mouse_x = -1; gnw_input_mouse_y = -1; gnw_bk_disabled = 0; gnw_game_paused = 0;
//     gnw_pause_key = 0x119 (Alt-P); gnw_pause_win_func = 0x43a7c0 (gnw_default_pause_window); gnw_screendump_func =
//     0x43a9d0 (gnw_default_screendump); gnw_screendump_key = 0x12e (Alt-C). EAX 0. A failure part-way cleans up
//     NOTHING (devices stay created). Saves every register. NO_SHADOW.
//   gnw_input_exit() -> gnw_hook_input(0); gnw_set_timer_resolution(0); [gnw_mouse_exit](); [gnw_kb_close]();
//     gnw_dinput_exit(); t = gnw_bk_list; while t { next = t->next (+8); [gnw_internal_free](t); t = next }. gnw_bk_list
//     is NOT cleared (dangling). EAX 0. NO_SHADOW. Caller: gnw_win_exit.
//   gnw_set_focus_func(fn) -> gnw_focus_func = fn. EAX = fn (untouched). Shadowable. Caller: game_init_timing.
//   gnw_build_normalized_keys() -> the table above; gnw_kb_layout = L (same value). EAX = 0xd0cf for every layout
//     (the last full `mov eax, imm` is a layout switch value < 0x100; then AL / AH take constants, last AL 0xcf, AH
//     0xd0). Saves EBX, ECX, EDX. Shadowable (pure). Callers: gnw_input_init, (dead) gnw_win95_input_init.
//   gnw_input_activate(on) -> gnw_hook_input(on); on != 0 ? gnw_mouse_device_acquire() : gnw_mouse_device_unacquire().
//     EAX = that one's (1 / 0). NO_SHADOW. Callers: gnw_input_init (1), gnw_window_proc (WM_ACTIVATEAPP 1 / 0).
//   gnw_hook_input(on) -> on == gnw_input_hooked -> EAX 0 (nothing). on != 0: gnw_keyboard_device_acquire() == 0 ->
//     EAX -1 (state unchanged); gnw_kb_hook_handle = [SetWindowsHookExA](WH_KEYBOARD 2, gnw_keyboard_hook 0x43b548,
//     hMod 0, thread 0). on == 0: gnw_keyboard_device_unacquire(); [UnhookWindowsHookEx](gnw_kb_hook_handle). Both:
//     [gnw_kb_clear](); gnw_input_hooked = on (the whole value). EAX 0. NOTE: a global hook with hMod 0 fails on NT
//     (ERROR_HOOK_NEEDS_HMOD): the handle is 0 and gnw_keyboard_hook is never called; UnhookWindowsHookEx(0) fails
//     quietly. Keep both calls anyway. Hidden caller 0x43b50c (dead). NO_SHADOW.
//   gnw_set_timer_resolution(on) (stack: TIMECAPS caps [esp], 8 bytes) -> on == 0: [timeEndPeriod](gnw_timer_period)
//     (even if Begin never ran: then 0), EAX 0. on != 0: [timeGetDevCaps](&caps, 8) != 0 -> EAX -1. Else p =
//     max(caps.wPeriodMin, 1) (UNSIGNED); p >= caps.wPeriodMax (unsigned) -> p = wPeriodMax; gnw_timer_period = p;
//     [timeBeginPeriod](p); EAX 0. NO_SHADOW (process-wide timer). Not shadowable anyway: a short jump leaves its body.
//   gnw_keyboard_hook(nCode, vk, lParam) __stdcall ret 0xc -> nCode < 0 -> EAX = [CallNextHookEx](gnw_kb_hook_handle,
//     nCode, vk, lParam). vk == VK_DELETE 0x2e && (lParam & 0x20000000 = Alt) && (SHORT)[GetAsyncKeyState](VK_CONTROL
//     0x11) < 0 -> EAX 0. vk == VK_ESCAPE 0x1b && GetAsyncKeyState(VK_CONTROL) < 0 -> 0. vk == VK_TAB 9 && Alt -> 0.
//     vk == VK_NUMLOCK 0x90 / VK_CAPITAL 0x14 / VK_SCROLL 0x91 -> CallNextHookEx(...). Anything else (including Delete
//     / Esc / Tab whose test failed) -> 1. (GetAsyncKeyState: for Delete only when the Alt bit is set; for Esc always;
//     the Delete path never re-tests as Esc since vk != 0x1b.) Called by Windows only (never by the game): NO_SHADOW, and in practice dead.
//   gnw_process_messages() (stack: MSG msg [esp] 0x1c bytes, ev [esp+0x1c]: {u8 scan, u8 down}) ->
//     IF gnw_program_active != 0 && [gnw_kb_is_disabled]() == 0:
//       while (gnw_keyboard_read_event(&ev) == 1) [gnw_keyboard_event](&ev);
//       now = [timeGetTime]() (IAT 0x4a71dc, directly -- not gnw_get_time);
//       for i = 0..255: t = gnw_key_stamps[i].time; t == -1 -> next. el = t > now (unsigned) ? 0x7fffffff : now - t;
//         lim = gnw_key_stamps[i].count != 0 ? gnw_key_repeat_rate : gnw_key_repeat_delay; el > lim (UNSIGNED) ->
//         ev.down = 1 (written first), ev.scan = i; [gnw_keyboard_event](&ev); THEN c = gnw_key_stamps[i].count (read
//         AFTER the call -- gnw_keyboard_event's key-down path has just set it to 0, and its time to gnw_get_time());
//         gnw_key_stamps[i].time = now; gnw_key_stamps[i].count = c + 1 (u16). (So the count is 1 after every repeat
//         and the delay/rate choice only sees 0 / 1; while a VCR playback swallows the event, the count keeps rising.)
//     ALWAYS: while ([PeekMessageA](&msg, 0, 0, 0, PM_REMOVE 1)) { [TranslateMessage](&msg); [DispatchMessageA](&msg) }.
//     EAX 0 (PeekMessage's last). Saves every register. NO_SHADOW. Callers: gnw_get_input (via bmport's hook or
//     rw_gnw_input.cpp), gnw_wait_while_inactive, 0x433c1f. DispatchMessageA re-enters the game through
//     gnw_window_proc (display.cpp's wndproc first).
//   gnw_wait_while_inactive() (no args; saves NO registers) -> gnw_focus_func -> call it (EAX 0). while
//     gnw_program_active == 0 { gnw_process_messages(); gnw_idle_func -> call it (EAX 0) }. gnw_focus_func -> call it
//     (EAX 1). EAX = the last call's result, else entry EAX. The callbacks are watcall pointers (call through
//     watcall(G(uint32_t, 0x45c3c8), 0) etc.). NO_SHADOW. Caller: gnw_get_input (only when gnw_program_active == 0).
// ---- DirectInput ----
//   gnw_dinput_init() (no args; gnw_input_init's EAX ignored) -> gnw_direct_input != 0 -> EAX 0 (QUIRK: "already
//     initialised" = failure, nothing released). r = [DirectInputCreateA](gnw_hinstance, 0x300, &gnw_direct_input, 0)
//     (thunk 0x457de4); r != 0 -> cleanup. ok = 1; gnw_dinput_mouse_init() != 1 -> ok = 0; gnw_dinput_keyboard_init()
//     (ALWAYS called) != 1 -> ok = 0. ok -> EAX 1. cleanup: gnw_keyboard_device_free(); gnw_mouse_device_free();
//     gnw_direct_input -> Release (+8), = 0. EAX 0. NO_SHADOW.
//   gnw_dinput_exit() -> keyboard: Unacquire (+0x20), Release (+8), = 0; mouse: the same; gnw_direct_input: Release,
//     = 0 (each only if non-zero). EAX = the last COM call's, else entry EAX. NO_SHADOW, PORT_VOID.
//   gnw_mouse_device_acquire() -> no device -> 0; r = Acquire(); EAX = (r == 0 || r == 1 /*S_FALSE*/) ? 1 : 0.
//   gnw_mouse_device_unacquire() -> no device -> 0; EAX = Unacquire() == 0 ? 1 : 0 (S_FALSE -> 0: asymmetric).
//   gnw_keyboard_device_acquire() / _unacquire(): the same on gnw_keyboard_device. (Keyboard Acquire is RECORDED.)
//   gnw_mouse_read(out) (stack: DIMOUSESTATE st [esp] 0x10) -> no device -> 0. gnw_mouse_device_acquire() != 1 -> 0.
//     GetDeviceState(0x10, &st) (+0x24) != 0 -> 0. out->dx = st.lX; out->dy = st.lY; out->left = (st.rgbButtons[0] &
//     0x80) != 0; out->right = (st.rgbButtons[1] & 0x80) != 0 (gnw_mouse_raw). EAX 1. (lZ, buttons 2-3 ignored.)
//     Callers: gnw_mouse_info, gnw_mouse_get_raw. RECORDED (SK_MOUSE).
//   gnw_keyboard_device_reset() (stack: count [esp]) -> no device / gnw_keyboard_device_acquire() != 1 -> EAX 0.
//     count = -1 (INFINITE); r = GetDeviceData(0x10, NULL, &count, 0) (+0x28: flushes the buffer); EAX = (r == 0 ||
//     r == 1) ? 1 : 0. Does NOT touch gnw_kb_event_index / _count. Callers: gnw_kb_init, gnw_kb_close (x2),
//     gnw_kb_clear, gnw_kb_simulate_key. (test/fuzz_targets.cpp's gnw_stub_platform() patches its first byte to `ret`.)
//   gnw_keyboard_read_event(out) (stack: count [esp]) -> no device / out == 0 / gnw_keyboard_device_acquire() != 1
//     -> EAX 0. (Acquire runs on EVERY call.) index >= count (SIGNED) -> count_local = 32; r = GetDeviceData(0x10,
//     gnw_kb_event_buf, &count_local, 0); r == 0 || r == 1 -> gnw_kb_event_index = 0, gnw_kb_event_count =
//     count_local (else both unchanged). index < count (signed) -> e = gnw_kb_event_buf + index * 16; out->scan =
//     (u8)e->ofs; ++gnw_kb_event_index; out->down = (e->data & 0x80) != 0 (the data's low byte); EAX 1. Else EAX 0.
//     Caller: gnw_process_messages.
//   gnw_dinput_mouse_init() -> CreateDevice(&GUID_SysMouse 0x45cfb0, &gnw_mouse_device, 0) (IDirectInput +0xc);
//     SetCooperativeLevel(gnw_hwnd, DISCL_EXCLUSIVE | DISCL_FOREGROUND = 5) (+0x34); SetDataFormat(0x456b00) (+0x2c);
//     all 0 -> EAX 1. Any failure: device != 0 -> Unacquire, Release, = 0; EAX 0.
//   gnw_dinput_keyboard_init() (stack: DIPROPDWORD p [esp] 0x14) -> CreateDevice(&GUID_SysKeyboard 0x45cfc0,
//     &gnw_keyboard_device, 0); SetCooperativeLevel(gnw_hwnd, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND = 6);
//     SetDataFormat(0x457b20); p = {dwSize 0x14, dwHeaderSize 0x10, dwObj 0, dwHow 0 (DIPH_DEVICE), dwData 32};
//     SetProperty(DIPROP_BUFFERSIZE = (REFGUID)1, &p) (+0x18); all 0 -> EAX 1; failure: cleanup as the mouse, EAX 0.
//   gnw_mouse_device_free() / gnw_keyboard_device_free() -> device != 0 -> Unacquire, Release, = 0. EAX = Release's,
//     else entry EAX. PORT_VOID.
//   All of these: NO_SHADOW (COM calls on devices; the keyboard's / mouse's are recorded by the session).
// ---- window ----
//   gnw_win_set_minimized_title(title) -> title == 0 -> EAX 0. gnw_mutex == -1: gnw_mutex = [CreateMutexA](0, TRUE,
//     title); [GetLastError]() != 0 -> gnw_already_running = 1, RETURN (EAX = GetLastError's; no title copied!).
//     [strncpy](gnw_title, title, 0x100) (the game's 0x45169c: zero-pads); gnw_title[0xff] = 0; EAX = strncpy's
//     result with AH cleared (0x4a3d10 -> 0x4a0010); gnw_hwnd != 0 -> EAX = [SetWindowTextA](gnw_hwnd, gnw_title).
//     NO_SHADOW. Caller: game_init_timing ("Atomic Bomberman" 0x458e34). In the port CreateMutexA is net.cpp's (a
//     per-process name, SetLastError(0)) so the "already running" branch is never taken.
//   gnw_create_window() (EAX ignored) -> gnw_hwnd != 0 -> EAX 0. hInst = gnw_hinstance (read first); h =
//     [GetSystemMetrics](SM_CYSCREEN 1) THEN w = GetSystemMetrics(SM_CXSCREEN 0) (call order!); gnw_hwnd =
//     [CreateWindowExA](WS_EX_TOPMOST 8, "GNW95 Class" 0x45ada0, gnw_title 0x4a3d10, WS_POPUP | WS_VISIBLE |
//     WS_SYSMENU 0x90080000, 0, 0, w, h, 0, 0, hInst, 0) (stored before the test); == 0 -> EAX -1. [UpdateWindow](
//     gnw_hwnd); [SetFocus](gnw_hwnd); EAX 0. NO_SHADOW. Caller: gnw_set_video_mode.
//   gnw_window_proc(hwnd, msg, wParam, lParam) __stdcall ret 0x10 (stack: RECT upd [esp], RECT r [esp+0x10]) ->
//     WM_ACTIVATEAPP 0x1c: gnw_program_active = wParam; wParam != 0 -> gnw_input_activate(1); [gnw_window_refresh_all](
//       &gnw_scr_rect); else gnw_input_activate(0). EAX 0 (no DefWindowProc).
//     WM_SETCURSOR 0x20: wParam == gnw_hwnd -> [SetCursor](0); EAX 1. Else default.
//     WM_SYSCOMMAND 0x112: (wParam & 0xfff0) == SC_SCREENSAVE 0xf140 or SC_MONITORPOWER 0xf170 -> EAX 0. Else default.
//     WM_DESTROY 2: [exit](0) (Watcom exit 0x44c98b, EAX 0) -- never returns.
//     WM_PAINT 0xf: [GetUpdateRect](hwnd, &upd, FALSE) == 1 (exactly 1) -> r = {upd.left, upd.top, upd.right - 1,
//       upd.bottom - 1}; [gnw_window_refresh_all](&r). THEN default (DefWindowProc validates).
//     default (every other message, and the fall-throughs above): EAX = [DefWindowProcA](hwnd, msg, wParam, lParam).
//     Compare chain order: msg < 0x1c { < 2 -> default; == 2 -> exit; == 0xf -> paint; else default }; == 0x1c; >
//     0x1c { < 0x20 -> default; == 0x20; == 0x112; else default } (all unsigned).
//     Called ONLY by Windows (CallWindowProcA from display.cpp's subclass; DispatchMessageA / SendMessage): it can't be
//     shadowed (NO_SHADOW) -- a second run would refresh / reactivate / exit twice. PORT_FN pops = 0x10.
// ---- video ----
//   gnw_mode_640x480x8() -> EAX = gnw_init_mode(640, 480) (saves EDX). Handed to gnw_win_init as a pointer by graf_init
//     (0x414e0a) and called through gnw_win_init's mode pointer 0x4a39a4. NO_SHADOW.
//   gnw_init_mode(w, h) -> EAX = gnw_set_video_mode(w, h, 8) (saves EBX). NO_SHADOW.
//   gnw_get_start_mode() -> `ret`: nothing; EAX = entry EAX. Its 5-byte patch (c3 8d 40 00 a3) overwrites the first
//     byte of the dead 0x442ebc and the shared `ret` the dead 0x442ea4 falls into -- harmless (both dead). The adapter
//     must return a.eax. Shadowable. Caller: gnw_win_init.
//   gnw_set_video_mode(w, h, bpp) -> gnw_create_window() (EAX = w, ignored) == -1 -> EAX -1. gnw_dd_init(w, h, bpp)
//     == -1 -> -1. gnw_scr_rect = {0, 0, w - 1, h - 1} (left, top, right, bottom order); [gnw_mmx_set_enabled](1);
//     bpp == 8: gnw_mouse_blit_trans = 0, gnw_mouse_blit = 0x4438f0, gnw_scr_blit = 0x4438f0 (show_rect_8); else:
//     gnw_scr_blit = 0x443ae4 (_8to16_stack), gnw_mouse_blit = 0x4439dc (_8to16), gnw_mouse_blit_trans = 0x443b50
//     (_8to16_key). Store the ORIGINAL addresses (the PORT_FN jmps reach the rewrites). EAX 0. NO_SHADOW.
//   gnw_get_shift_for_bit_mask(m) -> the index of the highest set bit of m (0 for m == 0): r = (m & 0xffff0000) ? 16 :
//     0 and keep that half; then & 0xff00ff00 -> |8; & 0xf0f0f0f0 -> |4; & 0xcccccccc -> |2; & 0xaaaaaaaa -> |1 (each
//     step keeps the masked value when non-zero). EAX = r (0..31). Pure: shadowable, fuzzable.
//   gnw_dd_init(w, h, bpp) (stack 0x48c: PALETTEENTRY ent[256] [esp], DDSURFACEDESC desc [esp+0x400] 0x6c,
//     DDPIXELFORMAT pf [esp+0x46c] 0x20) ->
//     gnw_ddraw != 0 (re-init): pal = gnw_dd_get_palette(); gnw_dd_exit(); r = gnw_dd_init(w, h, bpp) (recursion;
//       EBX still bpp); r == 0 -> gnw_dd_set_palette(pal) (pal == 0 -- GetEntries failed -- would fault in the 8-bit
//       path; keep it). EAX = r.
//     r = [DirectDrawCreate](0, &gnw_ddraw, 0) (thunk 0x457dea) != 0 -> -1.
//     ddraw->SetCooperativeLevel(gnw_hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN = 0x11) != 0 -> -1.
//     ddraw->SetDisplayMode(w, h, bpp) != 0 -> -1.
//     desc: all 0x6c bytes 0, then dwSize = 0x6c, dwFlags = DDSD_CAPS 1, ddsCaps.dwCaps (+0x68) = DDSCAPS_PRIMARYSURFACE
//       0x200; r = ddraw->CreateSurface(&desc, &gnw_dd_surface, 0); gnw_dd_surface2 = gnw_dd_surface (BEFORE the test);
//       r != 0 -> -1.
//     ent[i] = {peRed i, peGreen i, peBlue i, peFlags 0} for i < 256 (a grey ramp; built in both depths).
//     bpp == 8: ddraw->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256 = 0x44, ent, &gnw_dd_palette, 0) != 0 -> -1;
//       surface->SetPalette(gnw_dd_palette) != 0 -> -1; EAX 0.
//     else: pf.dwSize = 0x20 (the rest of pf uninitialised stack); gnw_dd_palette = 0; surface->GetPixelFormat(&pf)
//       != 0 -> -1; gnw_red_mask = pf.dwRBitMask (+0x10); gnw_green_mask = pf.dwGBitMask (+0x14); gnw_blue_mask =
//       pf.dwBBitMask (+0x18); gnw_red_shift = shift(red) - 7; gnw_green_shift = shift(green) - 7; gnw_blue_shift =
//       shift(blue) - 7 (gnw_get_shift_for_bit_mask, in that order). EAX 0.
//     Failures release NOTHING (objects stay in the globals). NO_SHADOW. Callers: gnw_set_video_mode, itself.
//   gnw_dd_exit() -> gnw_ddraw == 0 -> EAX = entry EAX. ddraw->RestoreDisplayMode(); surface != 0 -> Release,
//     gnw_dd_surface = gnw_dd_surface2 = 0; palette != 0 -> Release, = 0; ddraw->Release(); gnw_ddraw = 0. EAX 0.
//     Called through gnw_win_init's video-exit pointer 0x4a3990 (gnw_win_exit) and on gnw_win_init's failures; and by
//     gnw_dd_init. NO_SHADOW.
//   gnw_dd_set_palette(pal) (pal: 768 bytes, 6-bit RGB; stack: PALETTEENTRY ent[256] [esp]) ->
//     gnw_dd_palette != 0: ent[i] = {(u8)(pal[3i] << 2), (u8)(pal[3i+1] << 2), (u8)(pal[3i+2] << 2), peFlags 4
//       (PC_NOCOLLAPSE)} (8-BIT shifts: values > 63 lose their top bits); r = palette->SetEntries(0, 0, 256, ent).
//     else (16-bit): for i < 256: R = (u32)pal[3i] << 2, G = pal[3i+1] << 2, B = pal[3i+2] << 2 (32-bit); each
//       shifted by its gnw_*_shift (s > 0: << (s & 31); s <= 0: >> ((-s) & 31)) and & its mask; gnw_rgb16_table[i] =
//       (u16)(R | G | B). r = [gnw_window_refresh_all](&gnw_scr_rect).
//     Then gnw_update_palette_func != 0 -> r = call it (EAX r) (DEAD: never set). EAX = r. NO_SHADOW. Callers:
//     gnw_set_system_palette, gnw_dd_init.
//   gnw_dd_get_palette() (stack: PALETTEENTRY ent[256] [esp]) -> keeps rm = gnw_red_mask and WRITES IT BACK at every
//     exit (no-op store). gnw_dd_palette != 0: palette->GetEntries(0, 0, 256, ent) != 0 -> EAX 0. Else for i < 256:
//     gnw_palette_cache[3i] = ent[i].peRed >> 2, [3i+1] = peGreen >> 2, [3i+2] = peBlue >> 2. EAX 0x4a3c10.
//     else (16-bit): sr = gnw_red_shift + 2, sg = gnw_green_shift + 2, sb = gnw_blue_shift + 2; for i < 256: c =
//     gnw_rgb16_table[i]; each channel: v = c & mask; s > 0 ? v >> (s & 31) : v << ((-s) & 31); cache byte = (u8)(v >>
//     2) -- QUIRK: a second >> 2 on top of the + 2 (the result is the 6-bit value >> 2 for the usual masks). Write
//     order per entry: red, green, blue. EAX 0x4a3c10. NO_SHADOW (only reached from gnw_dd_init; the 16-bit path is
//     pure and fuzzable, the 8-bit one with a fake palette).
//   gnw_show_rect_8(src, src_pitch, unused, sx, sy, w, h, dx, dy) __cdecl (stack: DDSURFACEDESC desc [esp] 0x6c) ->
//     gnw_program_active == 0 -> return (EAX = entry EAX). LOCK: desc.dwSize = 0x6c (the rest uninitialised stack);
//     r = gnw_dd_surface->Lock(NULL, &desc, DDLOCK_WAIT 1, 0). r == 0: [gnw_buf_to_buf](src + sy * src_pitch + sx, w, h,
//     src_pitch, desc.lpSurface + dy * desc.lPitch + dx, desc.lPitch) (cdecl, 6 args); EAX = gnw_dd_surface->Unlock(
//     desc.lpSurface). r == DDERR_SURFACELOST 0x887601c2: r2 = gnw_dd_surface2->Restore(); r2 == 0 -> LOCK again (no
//     limit); else EAX r2. Any other r -> EAX r.
//   gnw_show_rect_8to16(same 9 args) __cdecl -> as show_rect_8, but `test eax, eax; jbe` (r == 0) for success, and the
//     copy is its own: d = desc.lpSurface + dy * lPitch + 2 * dx; s = src + sy * src_pitch + sx; LOOP: h = h - 1
//     STORED BACK INTO ITS OWN STACK ARGUMENT; h == -1 -> done; w != 0 -> for x < w: ((u16*)d)[x] = gnw_rgb16_table[
//     s[x]]; s += src_pitch; d += lPitch. (w, h unsigned: h == 0 copies nothing; a negative h runs ~4G rows.) Then
//     EAX = Unlock(desc.lpSurface). Surface-lost / other errors as show_rect_8. The h slot ends as 0xffffffff: write it
//     back through a.stack for exactness ((uint32_t*)a.stack)[6].
//   gnw_show_rect_8to16_stack(9 args) __cdecl -> pushes its 9 arguments again (same order) and calls
//     gnw_show_rect_8to16; EAX = its. (The callee decrements the COPY of h.)
//   gnw_show_rect_8to16_key(9 args, key) __cdecl (stack: desc [esp] 0x6c, key byte [esp+0x6c]) -> as _8to16 (h
//     decremented in ITS stack slot, arg 6), but per pixel: s[x] != (u8)key -> ((u16*)d)[x] = gnw_rgb16_table[s[x]];
//     key pixels leave d untouched.
//   Show-rects: NO_SHADOW (Lock / Unlock on the screen; the port's Unlock may hand a frame to the display); PORT_CDECL.
//   Callers: through gnw_scr_blit / gnw_mouse_blit / gnw_mouse_blit_trans only (rw_gnw_win.cpp blit9, rw_gnw_mouse.cpp,
//   rw_gnw_input.cpp's dump swaps them).
//
// RANDOMNESS: none. WALL CLOCK: gnw_process_messages (timeGetTime, recorded); the key-down events it forwards call
//   gnw_get_time inside gnw_keyboard_event. OS STATE: everything else (window, devices, timer period, mutex).
//
// QUIRKS TO KEEP
//  - gnw_dinput_init fails (0) when DirectInput already exists; gnw_input_init / gnw_dd_init clean nothing up on
//    failure; gnw_input_exit leaves gnw_bk_list dangling.
//  - gnw_build_normalized_keys leaves ~150 entries unwritten (incl. 0x56) and treats every layout but 0, 1, 3, 4 as 2.
//  - gnw_process_messages reads a key's repeat count after gnw_keyboard_event reset it (count stays 0 -> 1).
//  - gnw_mouse_device_unacquire / _keyboard_ treat S_FALSE as failure, acquire treats it as success.
//  - gnw_win_set_minimized_title returns before copying the title when GetLastError != 0; EAX has AH cleared.
//  - gnw_create_window asks SM_CYSCREEN before SM_CXSCREEN.
//  - gnw_dd_init: surface2 copied before the CreateSurface test; the palette pointer cleared before GetPixelFormat
//    (16-bit); recursion through gnw_dd_init on re-init.
//  - gnw_dd_set_palette: 8-bit << 2 in the palette path, 32-bit in the 16-bit path.
//  - gnw_dd_get_palette: the double >> 2 in the 16-bit path; gnw_red_mask written back.
//  - Show-rects: Restore on gnw_dd_surface2, Lock/Unlock on gnw_dd_surface; endless retry while Lock says
//    SURFACELOST and Restore succeeds; _8to16 / _key count h down in their own stack argument.
//  - gnw_window_proc stores WM_ACTIVATEAPP's whole wParam; WM_PAINT refreshes only when GetUpdateRect returns exactly 1.
//
// SHADOW-ABILITY: shadowable = gnw_set_focus_func, gnw_build_normalized_keys, gnw_get_shift_for_bit_mask,
//   gnw_get_start_mode. Everything else NO_SHADOW (Win32 / DirectX calls, recorded device reads, the timer, the
//   window, exit). gnw_window_proc and gnw_keyboard_hook are only ever called by Windows (stdcall callbacks).
//
// FOR THE FUZZ AUTHOR (test/fuzz.cpp maps the image with every import slot trapped; the case can plant fakes)
//  - Pure: gnw_build_normalized_keys (gnw_kb_layout 0..5, -1, random; gnw_norm_keys pre-filled with random bytes to
//    check the untouched entries), gnw_get_shift_for_bit_mask (0, single bits, random, 0xffffffff, 0x80000000),
//    gnw_set_focus_func, gnw_get_start_mode (EAX random), gnw_dd_get_palette with gnw_dd_palette = 0 (random
//    gnw_rgb16_table, masks, shifts -40..40 and random).
//  - With fake COM objects (plant a fake object pointer in the global, like g_dim_object for 0x45c518): gnw_dd_get_
//    palette / gnw_dd_set_palette (fake palette: GetEntries / SetEntries answer and log; set_palette's 16-bit path
//    calls gnw_window_refresh_all -- give it an empty window list or stub it), gnw_show_rect_8 / _8to16 / _8to16_stack
//    / _8to16_key (gnw_program_active 0 / 1; a fake surface whose Lock fills desc with a buffer canvas + pitch and
//    returns 0 / an error / SURFACELOST a bounded number of times -- an always-lost surface with a working Restore
//    loops forever; Unlock / Restore log), gnw_mouse_device_acquire / _unacquire / gnw_mouse_read (extend g_dim_vtbl),
//    gnw_keyboard_device_acquire / _unacquire / _reset / gnw_keyboard_read_event (fake GetDeviceData filling up to
//    *count 16-byte records; index / count planted including index > count, negatives), the _free functions,
//    gnw_dinput_exit, gnw_dinput_mouse_init / _keyboard_init (fake IDirectInput CreateDevice at +0xc), gnw_dd_exit.
//    NOTE gnw_stub_platform() in fuzz_targets.cpp patches `ret` over gnw_dd_set_palette, gnw_dd_get_palette and
//    gnw_keyboard_device_reset in the mapped image: targets for those three must not call it (and the original side
//    of their own cases needs the real bytes back).
//  - With fake IAT slots (point the slot at a logging fake for the case): gnw_set_timer_resolution (timeGetDevCaps
//    caps incl. wPeriodMin 0 / > max, errors; timeBegin/EndPeriod log), gnw_hook_input / gnw_input_activate
//    (SetWindowsHookExA / UnhookWindowsHookEx + gnw_kb_clear's own calls), gnw_keyboard_hook (GetAsyncKeyState,
//    CallNextHookEx; stdcall: pass 3 stack words, callee pops 0xc), gnw_win_set_minimized_title (CreateMutexA /
//    GetLastError / SetWindowTextA; gnw_mutex -1 or not; title 0 / long), gnw_create_window (GetSystemMetrics /
//    CreateWindowExA 0 or not / UpdateWindow / SetFocus), gnw_dd_init (DirectDrawCreate slot 0x4a74b4 -> a fake
//    IDirectDraw; every failure point; bpp 8 / 16; the re-init path), gnw_dinput_init (DirectInputCreateA slot
//    0x4a74a4).
//  - Session replay only: gnw_process_messages, gnw_wait_while_inactive, gnw_window_proc, gnw_input_init,
//    gnw_input_exit, gnw_set_video_mode, gnw_init_mode, gnw_mode_640x480x8 (start-up only).
//  - Hangs: show-rects (SURFACELOST + Restore OK forever; negative h); gnw_wait_while_inactive while
//    gnw_program_active stays 0; gnw_process_messages while PeekMessage keeps returning true.
//
// SPLIT (two transcription agents; suggested files hook/rw_gnw_dd.cpp and hook/rw_gnw_dinput.cpp)
//  A -- display / window / video / DirectDraw (16): gnw_win_set_minimized_title, gnw_mode_640x480x8,
//     gnw_get_start_mode, gnw_set_video_mode, gnw_init_mode, gnw_create_window, gnw_get_shift_for_bit_mask,
//     gnw_dd_init, gnw_dd_exit, gnw_dd_set_palette, gnw_dd_get_palette, gnw_show_rect_8, gnw_show_rect_8to16,
//     gnw_show_rect_8to16_stack, gnw_show_rect_8to16_key, gnw_window_proc.
//  B -- input / DirectInput / messages / keys (23): gnw_input_init, gnw_input_exit, gnw_set_focus_func,
//     gnw_build_normalized_keys, gnw_input_activate, gnw_hook_input, gnw_set_timer_resolution, gnw_keyboard_hook,
//     gnw_process_messages, gnw_wait_while_inactive, gnw_dinput_init, gnw_dinput_exit, gnw_mouse_device_acquire,
//     gnw_mouse_device_unacquire, gnw_mouse_read, gnw_keyboard_device_acquire, gnw_keyboard_device_unacquire,
//     gnw_keyboard_device_reset, gnw_keyboard_read_event, gnw_dinput_mouse_init, gnw_mouse_device_free,
//     gnw_dinput_keyboard_init, gnw_keyboard_device_free.
//  Cross-calls between the halves go through watcall(game::<name>_addr) (window_proc -> gnw_input_activate;
//  gnw_set_video_mode -> nothing of B), so each half builds alone.
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifndef G
#define G(type, addr) (*(type*)(addr))
#endif

// ---- constants ----
enum : uint32_t {
    GNWP_WM_DESTROY = 0x2, GNWP_WM_PAINT = 0xf, GNWP_WM_ACTIVATEAPP = 0x1c, GNWP_WM_SETCURSOR = 0x20,
    GNWP_WM_SYSCOMMAND = 0x112, GNWP_SC_SCREENSAVE = 0xf140, GNWP_SC_MONITORPOWER = 0xf170, GNWP_SC_MASK = 0xfff0,
    GNWP_PM_REMOVE = 1, GNWP_WH_KEYBOARD = 2,
    GNWP_VK_TAB = 0x09, GNWP_VK_CAPITAL = 0x14, GNWP_VK_CONTROL = 0x11, GNWP_VK_ESCAPE = 0x1b, GNWP_VK_DELETE = 0x2e,
    GNWP_VK_NUMLOCK = 0x90, GNWP_VK_SCROLL = 0x91, GNWP_KF_ALTDOWN = 0x20000000,
    GNWP_SM_CXSCREEN = 0, GNWP_SM_CYSCREEN = 1,
    GNWP_WS_EX_TOPMOST = 0x8, GNWP_WINDOW_STYLE = 0x90080000,   // WS_POPUP | WS_VISIBLE | WS_SYSMENU
    GNWP_DDSCL_EXCL_FULLSCREEN = 0x11,     // DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN
    GNWP_DDSD_CAPS = 1, GNWP_DDSCAPS_PRIMARYSURFACE = 0x200, GNWP_DDPCAPS_8BIT_ALLOW256 = 0x44,
    GNWP_DDLOCK_WAIT = 1, GNWP_PC_NOCOLLAPSE = 4,
    GNWP_DDERR_SURFACELOST = 0x887601c2,
    GNWP_DISCL_MOUSE = 5,                  // DISCL_EXCLUSIVE | DISCL_FOREGROUND
    GNWP_DISCL_KEYBOARD = 6,               // DISCL_NONEXCLUSIVE | DISCL_FOREGROUND
    GNWP_DIPROP_BUFFERSIZE = 1,            // (REFGUID)1
    GNWP_DI_VERSION = 0x300, GNWP_S_FALSE = 1,
    GNWP_KB_EVENTS = 32, GNWP_DI_EVENT_SIZE = 0x10, GNWP_DIMOUSESTATE_SIZE = 0x10,
    GNWP_DDSURFACEDESC_SIZE = 0x6c, GNWP_DDPIXELFORMAT_SIZE = 0x20, GNWP_TIMECAPS_SIZE = 8,
    GNWP_TITLE_LEN = 0x100,
    GNWP_PAUSE_KEY = 0x119, GNWP_SCREENDUMP_KEY = 0x12e,       // Alt-P, Alt-C (gnw_input_init)
    GNWP_NO_STAMP = 0xffffffff,            // gnw_key_stamps[].time of a key that is up
    GNWP_TICKS_WRAPPED = 0x7fffffff,       // the elapsed time when the stamp is ahead of now
};

// ---- vtable byte offsets (COM: `this` first, __stdcall) ----
enum : uint32_t {
    GNWP_COM_RELEASE = 0x08,
    GNWP_DD_CREATE_PALETTE = 0x14, GNWP_DD_CREATE_SURFACE = 0x18, GNWP_DD_RESTORE_DISPLAY_MODE = 0x4c,
    GNWP_DD_SET_COOPERATIVE_LEVEL = 0x50, GNWP_DD_SET_DISPLAY_MODE = 0x54,
    GNWP_DDS_GET_PIXEL_FORMAT = 0x54, GNWP_DDS_LOCK = 0x64, GNWP_DDS_RESTORE = 0x6c, GNWP_DDS_SET_PALETTE = 0x7c,
    GNWP_DDS_UNLOCK = 0x80,
    GNWP_DDP_GET_ENTRIES = 0x10, GNWP_DDP_SET_ENTRIES = 0x18,
    GNWP_DI_CREATE_DEVICE = 0x0c,
    GNWP_DID_SET_PROPERTY = 0x18, GNWP_DID_ACQUIRE = 0x1c, GNWP_DID_UNACQUIRE = 0x20, GNWP_DID_GET_DEVICE_STATE = 0x24,
    GNWP_DID_GET_DEVICE_DATA = 0x28, GNWP_DID_SET_DATA_FORMAT = 0x2c, GNWP_DID_SET_COOPERATIVE_LEVEL = 0x34,
};

// ---- DDSURFACEDESC / DDPIXELFORMAT field offsets the code uses ----
enum : uint32_t {
    GNWP_DESC_SIZE = 0x00, GNWP_DESC_FLAGS = 0x04, GNWP_DESC_PITCH = 0x10, GNWP_DESC_SURFACE = 0x24,
    GNWP_DESC_CAPS = 0x68,
    GNWP_PF_SIZE = 0x00, GNWP_PF_RMASK = 0x10, GNWP_PF_GMASK = 0x14, GNWP_PF_BMASK = 0x18,
};

// ---- the original addresses stored in the blit pointers / handed to Windows ----
enum : uint32_t {
    GNWP_SHOW_RECT_8 = 0x4438f0, GNWP_SHOW_RECT_8TO16 = 0x4439dc, GNWP_SHOW_RECT_8TO16_STACK = 0x443ae4,
    GNWP_SHOW_RECT_8TO16_KEY = 0x443b50, GNWP_KEYBOARD_HOOK = 0x43b548, GNWP_WINDOW_PROC = 0x443e3c,
    GNWP_DEFAULT_PAUSE_WINDOW = 0x43a7c0, GNWP_DEFAULT_SCREENDUMP = 0x43a9d0,
    GNWP_CLASS_NAME = 0x45ada0,            // "GNW95 Class"
    GNWP_GUID_SYSMOUSE = 0x45cfb0, GNWP_GUID_SYSKEYBOARD = 0x45cfc0,
    GNWP_DF_DIMOUSE = 0x456b00, GNWP_DF_DIKEYBOARD = 0x457b20,
};

#pragma pack(push, 1)

// gnw_key_stamps[256] (0x4a2db0), indexed by the raw DirectInput scan code.
struct gnw_key_stamp {
    uint32_t time;           // +0 gnw_get_time() when it went down / was last repeated; GNWP_NO_STAMP = up
    uint16_t count;          // +4 repeats so far (0 -> the delay applies, else the rate)
    uint16_t pad;            // +6 never written
};
static_assert(sizeof(gnw_key_stamp) == 8, "key stamp");

// What gnw_keyboard_read_event hands out and gnw_keyboard_event takes (process_messages' [esp+0x1c]).
struct gnw_kb_raw_event {
    uint8_t scan;            // +0 the DIK code (gnw_keyboard_event maps it through gnw_norm_keys)
    uint8_t down;            // +1 1 pressed / repeated, 0 released
};
static_assert(sizeof(gnw_kb_raw_event) == 2, "raw key event");

// A DirectInput buffered event (gnw_kb_event_buf[32], DIDEVICEOBJECTDATA).
struct gnw_di_event {
    uint32_t ofs;            // +0x0 the DIK code (low byte used)
    uint32_t data;           // +0x4 bit 7 = down
    uint32_t time;           // +0x8
    uint32_t seq;            // +0xc
};
static_assert(sizeof(gnw_di_event) == GNWP_DI_EVENT_SIZE, "di event");

// gnw_mouse_read's output.
struct gnw_mouse_raw {
    int32_t dx;              // +0 DIMOUSESTATE.lX
    int32_t dy;              // +4 lY
    uint8_t left;            // +8 (rgbButtons[0] & 0x80) != 0
    uint8_t right;           // +9 (rgbButtons[1] & 0x80) != 0
};
static_assert(sizeof(gnw_mouse_raw) == 10, "mouse raw");

// DIPROPDWORD as gnw_dinput_keyboard_init fills it.
struct gnw_dipropdword {
    uint32_t size;           // +0x00 0x14
    uint32_t header_size;    // +0x04 0x10
    uint32_t obj;            // +0x08 0
    uint32_t how;            // +0x0c 0 (DIPH_DEVICE)
    uint32_t data;           // +0x10 32 (the buffer size)
};
static_assert(sizeof(gnw_dipropdword) == 0x14, "dipropdword");

// TIMECAPS (gnw_set_timer_resolution).
struct gnw_timecaps {
    uint32_t period_min;     // +0
    uint32_t period_max;     // +4
};
static_assert(sizeof(gnw_timecaps) == GNWP_TIMECAPS_SIZE, "timecaps");

#pragma pack(pop)

// ---- globals ----
#define gnw_idle_func             G(uint32_t, 0x45c3c4)      // watcall fn, called in the inactive wait (never set)
#define gnw_focus_func            G(uint32_t, 0x45c3c8)      // watcall fn(EAX 0 / 1); match_net_abort
#define gnw_key_repeat_rate       G(uint32_t, 0x45c3cc)      // 80 ms
#define gnw_key_repeat_delay      G(uint32_t, 0x45c3d0)      // 500 ms
#define gnw_input_hooked          G(int32_t, 0x45c3d4)       // gnw_hook_input's state
#define gnw_timer_period          G(uint32_t, 0x45c3d8)      // timeBeginPeriod's argument
#define gnw_ddraw                 G(uint32_t, 0x45c4b0)      // IDirectDraw*
#define gnw_dd_surface            G(uint32_t, 0x45c4b4)      // IDirectDrawSurface* (primary)
#define gnw_dd_surface2           G(uint32_t, 0x45c4b8)      // the same pointer; Restore goes through this one
#define gnw_dd_palette            G(uint32_t, 0x45c4bc)      // IDirectDrawPalette* (0 in 16-bit modes)
#define gnw_update_palette_func   G(uint32_t, 0x45c4c4)      // watcall fn after a palette change (never set)
#define gnw_hwnd                  G(uint32_t, 0x45c4d0)      // HWND (= sound_lib.h snd_game_hwnd)
#define gnw_hinstance             G(uint32_t, 0x45c4d4)      // HINSTANCE (gnw_winmain)
#define gnw_program_active        G(int32_t, 0x45c4e0)       // WM_ACTIVATEAPP's wParam; the port holds it at 1
#define gnw_already_running       G(int32_t, 0x45c460)       // CreateMutexA left GetLastError != 0
#define gnw_mutex                 G(uint32_t, 0x45c464)      // -1 until gnw_win_set_minimized_title
#define gnw_direct_input          G(uint32_t, 0x45c514)      // IDirectInputA*
#define gnw_mouse_device          G(uint32_t, 0x45c518)      // IDirectInputDeviceA* (mouse)
#define gnw_keyboard_device       G(uint32_t, 0x45c51c)      // IDirectInputDeviceA* (keyboard)
#define gnw_kb_event_index        G(int32_t, 0x45c520)       // next unread gnw_kb_event_buf entry
#define gnw_kb_event_count        G(int32_t, 0x45c524)       // entries read by the last GetDeviceData
#define gnw_mouse_blit_trans      G(uint32_t, 0x49d7f8)      // cdecl(10): 0 / GNWP_SHOW_RECT_8TO16_KEY
#define gnw_mouse_blit            G(uint32_t, 0x49d7fc)      // cdecl(9): GNWP_SHOW_RECT_8 / GNWP_SHOW_RECT_8TO16
#define gnw_kb_layout             G(uint32_t, 0x4a2ca4)      // 0 US, 1 FR, 2 DE, 3 IT, 4 ES
#define gnw_norm_keys             ((uint8_t*)0x4a2cb0)       // [256] DIK -> GNW scan code
#define gnw_key_stamps            ((gnw_key_stamp*)0x4a2db0) // [256] (ends 0x4a35b0)
#define gnw_kb_hook_handle        G(uint32_t, 0x4a3790)      // HHOOK (0: the global hook fails on NT)
#define gnw_using_msec_timer      G(uint32_t, 0x4a3794)      // gnw_input_init's argument (write-only)
#define gnw_scr_rect              ((int32_t*)0x4a3be0)       // [4] left, top, right, bottom
#define gnw_blue_mask             G(uint32_t, 0x4a3bf0)
#define gnw_green_mask            G(uint32_t, 0x4a3bf4)
#define gnw_red_mask              G(uint32_t, 0x4a3bf8)
#define gnw_blue_shift            G(int32_t, 0x4a3bfc)       // highest mask bit - 7
#define gnw_red_shift             G(int32_t, 0x4a3c00)
#define gnw_green_shift           G(int32_t, 0x4a3c04)
#define gnw_scr_blit              G(uint32_t, 0x4a3c08)      // cdecl(9): GNWP_SHOW_RECT_8 / GNWP_SHOW_RECT_8TO16_STACK
#define gnw_rgb16_table           ((uint16_t*)0x4a39e0)      // [256] 16-bit pixel per index (16-bit modes)
#define gnw_palette_cache         ((uint8_t*)0x4a3c10)       // [768] gnw_dd_get_palette's result
#define gnw_title                 ((char*)0x4a3d10)          // [256] window title / mutex name
#define gnw_kb_event_buf          ((gnw_di_event*)0x4a3ea0)  // [32]
// rw_gnw_input.cpp's (gnw_input_init initialises them; names from game_globals.inc where it has one)
#define gnw_screendump_func       G(uint32_t, 0x4a3798)      // GNWP_DEFAULT_SCREENDUMP
#define gnw_input_mouse_x         G(int32_t, 0x4a37a0)       // -1
#define gnw_input_mouse_y         G(int32_t, 0x4a37a4)       // -1
#define gnw_bk_list               G(uint32_t, 0x4a37a8)      // ticker list head; 0 (input_exit frees it, no clear)
#define gnw_game_paused           G(int32_t, 0x4a37ac)       // 0
#define gnw_screendump_key        G(int32_t, 0x4a37b0)       // GNWP_SCREENDUMP_KEY
#define gnw_pause_key             G(int32_t, 0x4a37b4)       // GNWP_PAUSE_KEY
#define gnw_inbuf_out             G(int32_t, 0x4a37b8)       // -1
#define gnw_pause_win_func        G(uint32_t, 0x4a37bc)      // GNWP_DEFAULT_PAUSE_WINDOW
#define gnw_inbuf_in              G(int32_t, 0x4a37c0)       // 0
#define gnw_bk_disabled           G(int32_t, 0x4a37c4)       // 0
// Other modules' globals read here: gnw_win_init's mode pointer 0x4a39a4 and video exit 0x4a3990; the VCR state
// 0x45c530 (inside gnw_keyboard_event).

// ---- the IAT slots this code calls through (read at call time) ----
#define iat_CallNextHookEx        G(uint32_t, 0x4a7144)
#define iat_CreateWindowExA       G(uint32_t, 0x4a7148)      // display.cpp patches it
#define iat_DefWindowProcA        G(uint32_t, 0x4a714c)
#define iat_DispatchMessageA      G(uint32_t, 0x4a7150)      // session.cpp patches it
#define iat_GetAsyncKeyState      G(uint32_t, 0x4a7154)
#define iat_GetSystemMetrics      G(uint32_t, 0x4a715c)
#define iat_GetUpdateRect         G(uint32_t, 0x4a7160)
#define iat_PeekMessageA          G(uint32_t, 0x4a7170)      // session.cpp patches it
#define iat_SetCursor             G(uint32_t, 0x4a7178)      // input.cpp patches it (no-op)
#define iat_SetFocus              G(uint32_t, 0x4a717c)
#define iat_SetWindowTextA        G(uint32_t, 0x4a7180)
#define iat_SetWindowsHookExA     G(uint32_t, 0x4a7184)
#define iat_TranslateMessage      G(uint32_t, 0x4a718c)
#define iat_UnhookWindowsHookEx   G(uint32_t, 0x4a7190)
#define iat_UpdateWindow          G(uint32_t, 0x4a7194)
#define iat_timeBeginPeriod       G(uint32_t, 0x4a71d0)
#define iat_timeEndPeriod         G(uint32_t, 0x4a71d4)
#define iat_timeGetDevCaps        G(uint32_t, 0x4a71d8)
#define iat_timeGetTime           G(uint32_t, 0x4a71dc)      // session.cpp patches it (recorded)
#define iat_CreateMutexA          G(uint32_t, 0x4a726c)      // net.cpp patches it
#define iat_GetLastError          G(uint32_t, 0x4a7284)
#define iat_DirectInputCreateA    G(uint32_t, 0x4a74a4)      // via thunk 0x457de4 (game::DirectInputCreateA_addr)
#define iat_DirectDrawCreate      G(uint32_t, 0x4a74b4)      // via thunk 0x457dea (game::DirectDrawCreate_addr); display.cpp

// Call an import / a thunk __stdcall: every argument a 32-bit word (pointers, handles, ints).
//   gnwp_stdcall(iat_PeekMessageA, msg, 0u, 0u, 0u, 1u)   gnwp_stdcall(game::DirectDrawCreate_addr, 0u, &gnw_ddraw, 0u)
template <class... A> inline uint32_t gnwp_stdcall(uint32_t fn, A... a) {
    typedef uint32_t(__stdcall* F)(A...);
    return ((F)fn)(a...);
}
// Call a COM method: obj = the interface pointer (as stored in the globals), off = GNWP_* vtable offset.
//   gnwp_com_call(gnw_dd_surface, GNWP_DDS_UNLOCK, desc_surface)
template <class... A> inline uint32_t gnwp_com_call(uint32_t obj, uint32_t off, A... a) {
    typedef uint32_t(__stdcall* F)(uint32_t, A...);
    return ((F)(*(uint32_t*)(*(uint32_t*)obj + off)))(obj, a...);
}

// ---- the normalized key table (gnw_build_normalized_keys), as data ----
// gnwp_norm_keys_fixed[dik]: the byte stored for every layout; -1 = never written (keeps its old value);
// -2 = layout-dependent (gnwp_norm_keys_by_layout).
static const int16_t gnwp_norm_keys_fixed[256] = {
      -1, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b,   -2,   -2, 0x0e, 0x0f,
      -2,   -2, 0x12, 0x13, 0x14,   -2, 0x16, 0x17, 0x18, 0x19,   -2,   -2, 0x1c, 0x1d,   -2, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,   -2,   -2,   -2, 0x2a,   -2,   -2, 0x2d, 0x2e, 0x2f,
    0x30, 0x31,   -2,   -2,   -2,   -2, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f,
    0x50, 0x51, 0x52, 0x53,   -1,   -1,   -1, 0x57, 0x58,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
      -1,   -1,   -1,   -1, 0xff, 0xff, 0xff,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
    0xff,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1, 0xff,   -1, 0xff,   -1, 0xff,   -1,   -1,
      -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1, 0xff,   -1,   -1,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,   -1,   -1,   -1,   -1, 0x9c, 0x9d,   -1,   -1,
      -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
      -1,   -1,   -1, 0xff,   -1, 0xb5,   -1, 0x54, 0xb8,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
      -1,   -1,   -1,   -1,   -1,   -1,   -1, 0xc7, 0xc8, 0xc9,   -1, 0xcb,   -1, 0xcd,   -1, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3,   -1,   -1,   -1,   -1,   -1,   -1,   -1, 0xff, 0xff, 0xff,   -1,   -1,
      -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
      -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,   -1,
};
// {dik, L == 0 (US), L == 1 (FR), any other L (DE: 2, 5, -1, ...), L == 3 or 4 (IT / ES)}
static const uint8_t gnwp_norm_keys_by_layout[17][5] = {
    {0x0c, 0x0c, 0x07, 0x35, 0x35},
    {0x0d, 0x0d, 0x0d, 0x0b, 0x0b},
    {0x10, 0x10, 0x1e, 0x10, 0x10},
    {0x11, 0x11, 0x2c, 0x11, 0x11},
    {0x15, 0x15, 0x15, 0x2c, 0x15},
    {0x1a, 0x1a, 0x06, 0x09, 0x1a},
    {0x1b, 0x1b, 0x0c, 0x0a, 0x1b},
    {0x1e, 0x1e, 0x10, 0x1e, 0x1e},
    {0x27, 0x27, 0x33, 0x33, 0x33},
    {0x28, 0x28, 0x05, 0x0d, 0x0c},
    {0x29, 0x29, 0x03, 0x1b, 0x00},
    {0x2b, 0x2b, 0x09, 0x0c, 0x29},
    {0x2c, 0x2c, 0x11, 0x15, 0x2c},
    {0x32, 0x32, 0x27, 0x32, 0x32},
    {0x33, 0x33, 0x32, 0x33, 0x33},
    {0x34, 0x34, 0x33, 0x34, 0x34},
    {0x35, 0x35, 0x34, 0x08, 0x08},
};
// The column of gnwp_norm_keys_by_layout for a layout value.
inline int gnwp_norm_keys_column(uint32_t layout) {
    return layout == 0 ? 1 : layout == 1 ? 2 : (layout == 3 || layout == 4) ? 4 : 3;
}

// Function signatures (watcall unless noted; results in EAX):
//   gnw_input_init(flags) -> 0 / -1   gnw_input_exit() -> 0   gnw_set_focus_func(fn) -> fn
//   gnw_build_normalized_keys() -> 0xd0cf   gnw_input_activate(on) -> 1 / 0   gnw_hook_input(on) -> 0 / -1
//   gnw_set_timer_resolution(on) -> 0 / -1   gnw_keyboard_hook(nCode, vk, lParam) __stdcall ret 0xc -> 0 / 1 / next
//   gnw_process_messages() -> 0   gnw_wait_while_inactive() -> callback's / entry EAX
//   gnw_win_set_minimized_title(title)   gnw_mode_640x480x8() -> 0 / -1   gnw_get_start_mode() (EAX unchanged)
//   gnw_set_video_mode(w, h, bpp) -> 0 / -1   gnw_init_mode(w, h) -> 0 / -1   gnw_create_window() -> 0 / -1
//   gnw_get_shift_for_bit_mask(mask) -> bit   gnw_dd_init(w, h, bpp) -> 0 / -1   gnw_dd_exit() -> 0 / entry EAX
//   gnw_dd_set_palette(pal) -> SetEntries' / refresh_all's   gnw_dd_get_palette() -> 0x4a3c10 / 0
//   gnw_show_rect_8(src, src_pitch, unused, sx, sy, w, h, dx, dy) __cdecl   gnw_show_rect_8to16(same) __cdecl
//   gnw_show_rect_8to16_stack(same) __cdecl   gnw_show_rect_8to16_key(same 9, key) __cdecl
//   gnw_window_proc(hwnd, msg, wParam, lParam) __stdcall ret 0x10 -> LRESULT
//   gnw_dinput_init() -> 1 / 0   gnw_dinput_exit()   gnw_mouse_device_acquire() -> 1 / 0
//   gnw_mouse_device_unacquire() -> 1 / 0   gnw_mouse_read(gnw_mouse_raw* out) -> 1 / 0
//   gnw_keyboard_device_acquire() / _unacquire() / _reset() -> 1 / 0   gnw_keyboard_read_event(gnw_kb_raw_event* out)
//   -> 1 / 0   gnw_dinput_mouse_init() / gnw_dinput_keyboard_init() -> 1 / 0   gnw_mouse_device_free() /
//   gnw_keyboard_device_free()
// game_api.h signatures that are WRONG: gnw_keyboard_hook (3 STACK args, __stdcall -- not 4 regs + 3 stack);
// gnw_window_proc (4 STACK args, __stdcall -- not 4 regs + 4 stack); gnw_show_rect_8 / _8to16 / _8to16_stack (9 stack
// args, __cdecl -- the wrappers have none); gnw_show_rect_8to16_key (10, __cdecl); gnw_process_messages,
// gnw_wait_while_inactive, gnw_create_window, gnw_keyboard_device_reset take nothing (harmless extra registers).
// PORT_FN: pops 0x10 (gnw_window_proc), 0xc (gnw_keyboard_hook), PORT_CDECL for the four show-rects, 0 otherwise.
// Prologues (whole instructions): gnw_input_exit 52 31 c0 e8 74 0f 00 00 and gnw_input_activate 52 89 c2 e8 14 00 00
// 00 contain a rel32 call (fine for the 5-byte check: the bytes are fixed in the image); gnw_get_start_mode c3 8d 40
// 00 a3 spans into the dead 0x442ebc; gnw_set_focus_func a3 c8 c3 45 00 is its whole first instruction.
// Outside callees (game_api.h): gnw_kb_init, gnw_kb_close, gnw_kb_clear, gnw_kb_is_disabled, gnw_mouse_init,
// gnw_mouse_exit, gnw_clear_time_stamps, gnw_keyboard_event, gnw_internal_free, gnw_window_refresh_all,
// gnw_mmx_set_enabled, gnw_buf_to_buf (cdecl, 6), strncpy, exit, DirectDrawCreate / DirectInputCreateA (thunks), the
// IAT slots above, the COM methods above.
