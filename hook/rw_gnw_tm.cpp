// bmport -- stage 2.2c: GNW's timed messages: up to five little windows that close themselves after a while
// (or when clicked). Making one (win_timed_msg) isn't reachable; setting up, the ticker that closes them,
// closing them and the click are.
//
//   0x49d758 the messages, a ring of 5 {when, window, slot}: 0x49d798 the oldest (-1 none), 0x49d7a0 the next
//   free. 0x49d728 the 5 screen slots {used, y}. 0x49d794 how long one stays (3000 ms); 0x49d79c the screen's
//   middle; 0x49d750/0x49d7a4 the border; 0x49d754 a message's height. 0x45c308 the ticker running.
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

struct Msg { uint32_t when, win; int32_t slot; };
struct Slot { int32_t used, y; };
Msg* msgs() { return (Msg*)0x49d758; }
Slot* slots() { return (Slot*)0x49d728; }
int32_t& oldest() { return G(int32_t, 0x49d798); }
int32_t& free_at() { return G(int32_t, 0x49d7a0); }
const uint32_t k_watch = 0x430b28;

// Empty, 3 s each, the slots spaced down the screen from a quarter of its height
uint32_t intr_init_() {
    const int32_t bottom = G(int32_t, 0x4a3bec);
    free_at() = 0;
    oldest() = -1;
    G(uint32_t, 0x49d794) = 3000;
    G(int32_t, 0x49d79c) = G(int32_t, 0x4a3be8) >> 1;
    const int32_t top = bottom >> 2, step = bottom >> 3;
    const int32_t border = bottom < 0x1df ? 10 : 16;
    G(int32_t, 0x49d750) = border;
    G(int32_t, 0x49d7a4) = border;
    G(int32_t, 0x49d754) = (int32_t)watcall(G(uint32_t, 0x45c37c)) + 2 * G(int32_t, 0x49d7a4);
    int32_t y = top;
    for (int k = 0; k < 5; k++, y += step) {
        slots()[k].y = y;
        slots()[k].used = 0;
    }
    return 0x28;
}
// Is ring index i one of the messages up
int32_t tm_index_active_(int32_t i) {
    const int32_t first = oldest(), end = free_at();
    if (first == end) return 1;
    if (first < end) return i >= first && i < end;
    return i < end || i >= first;
}
// The oldest closed (its slot freed); none left stops the ticker
void tm_kill_msg_() {
    int32_t h = oldest();
    if (h != -1) {
        watcall(game::gnw_window_destroy_addr, msgs()[h].win);
        h = oldest();
        slots()[msgs()[h].slot].used = 0;
        if (++h == 5) h = 0;
        if (h == free_at()) {
            free_at() = 0;
            oldest() = -1;
            watcall(game::gnw_remove_ticker_addr, k_watch);
            h = oldest();
        }
    }
    oldest() = h;
}
// Message i closed out of turn: the older ones move up a place in the ring
void tm_kill_out_of_order_(int32_t i) {
    if (oldest() == -1) return;
    if (!watcall(game::gnw_tm_index_active_addr, (uint32_t)i)) return;
    watcall(game::gnw_window_destroy_addr, msgs()[i].win);
    slots()[msgs()[i].slot].used = 0;
    for (int32_t at = i; at != oldest();) {
        int32_t from = at - 1;
        if (from < 0) from = 4;
        memcpy(&msgs()[at], &msgs()[from], sizeof(Msg));
        at = from;
    }
    if (++oldest() == 5) oldest() = 0;
    if (oldest() == free_at()) {
        free_at() = 0;
        oldest() = -1;
        watcall(game::gnw_remove_ticker_addr, k_watch);
    }
}
// The ticker: the ones whose time is up closed, oldest first
void tm_watch_msgs_() {
    if (G(int32_t, 0x45c308)) return;
    G(int32_t, 0x45c308) = 1;
    while (oldest() != -1) {
        if (watcall(game::gnw_ticks_since_addr, msgs()[oldest()].when) < G(uint32_t, 0x49d794)) break;
        watcall(game::gnw_tm_kill_msg_addr);
    }
    G(int32_t, 0x45c308) = 0;
}
void intr_exit_() {
    watcall(game::gnw_remove_ticker_addr, k_watch);
    while (oldest() != -1) watcall(game::gnw_tm_kill_msg_addr);
}
// A message's button clicked: the message whose window it is closed
void tm_click_response_(uint32_t button) {
    int32_t h = oldest();
    if (h == -1) return;
    const uint32_t win = watcall(game::gnw_button_get_window_id_addr, button);
    for (;;) {
        if (win == msgs()[h].win) {
            watcall(game::gnw_tm_kill_out_of_order_addr, (uint32_t)h);
            return;
        }
        if (++h == 5) h = 0;
        if (h == oldest() || !watcall(game::gnw_tm_index_active_addr, (uint32_t)h)) return;
    }
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(intr_init) { (void)a; return intr_init_(); }
ADAPTER(intr_exit) { (void)a; intr_exit_(); return 0; }
ADAPTER(watch_msgs) { (void)a; tm_watch_msgs_(); return 0; }
ADAPTER(kill_msg) { (void)a; tm_kill_msg_(); return 0; }
ADAPTER(kill_out_of_order) { tm_kill_out_of_order_((int32_t)a.eax); return 0; }
ADAPTER(click_response) { tm_click_response_(a.eax); return 0; }
ADAPTER(index_active) { return (uint32_t)tm_index_active_((int32_t)a.eax); }

}  // namespace

// (closing windows and the clock: not shadowed)
PORT_FN(gnw_intr_init, intr_init_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(gnw_intr_exit, intr_exit_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0xb8, 0x28, 0x0b, 0x43, 0x00)
PORT_FN(gnw_tm_watch_msgs, watch_msgs_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x51, 0x83, 0x3d, 0x08)
PORT_FN(gnw_tm_kill_msg, kill_msg_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x52, 0x56, 0x8b, 0x1d)
PORT_FN(gnw_tm_kill_out_of_order, kill_out_of_order_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x51, 0x52, 0x56, 0x57, 0x55)
PORT_FN(gnw_tm_click_response, click_response_in, 0, 0, PORT_NO_SHADOW | PORT_VOID, 0x53, 0x8b, 0x15, 0x98, 0xd7)
PORT_FN(gnw_tm_index_active, index_active_in, 0, 0, 0, 0x53, 0x51, 0x8b, 0x1d, 0x98)
