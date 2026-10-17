// bmport -- the OS replayed to a rewrite during a shadow check (osreplay.cpp).
#pragma once

void os_replay_install();               // the game's imports through the replay (when anything is shadowed)
void os_replay_install_net();           // and the Winsock calls, once net.cpp has taken them over
void os_replay_original();              // the original's turn begins: calls made and recorded
void os_replay_rewrite();               // the rewrite's turn: calls answered from the record
int os_replay_compare(char* msg, int n);   // after the rewrite: 1 and a message if it asked differently
void os_replay_finish();                // the check is over: put-off frees done, the record dropped
void os_replay_report();
