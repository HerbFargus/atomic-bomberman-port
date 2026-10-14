// fuzz -- what the rewrites use from the DLL, for the test program.
#define _CRT_SECURE_NO_WARNINGS
#include <stdarg.h>
#include <stdio.h>
#include "../hook/bmport.h"
#include "../hook/port.h"

static bool g_quiet = true;     // the rewrites' own logging (first-call notes) is noise here
void logf(const char* fmt, ...) {
    if (g_quiet) return;
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
    putchar('\n');
}
// the shadow thunks PORT_FN defines are never entered here
extern "C" uint32_t __cdecl port_shadow_entry(const WatcomArgs&, PortFn*) { return 0; }
// get_input's rewrite paces the frame first: nothing to show here
void __cdecl frame_pace() {}
