Atomic Bomberman -- modern port for Windows

You need your own copy of Atomic Bomberman (version 1.0, the one with BM95.EXE). Nothing from the game is included.

Run:   unzip into your Atomic Bomberman folder (next to BM95.EXE) and start bmport.exe.

Alt+Enter switches between fullscreen and a window. Gamepads work: A drops a bomb, B is the special.

Optional settings go in a text file called bmport.ini in the game folder:

  [display]
  fullscreen=1            start fullscreen
  [net]
  host=<address>          only to join an internet game: the host's address (the host forwards UDP port 25669)

LAN games need no settings. Serial and modem play are not available. The log is bmport.log in the game folder.

https://github.com/HerbFargus/atomic-bomberman-port
Licence: GPL-3.0 (LICENSE.txt). SDL2 is under the zlib licence (LICENSE-SDL2.txt).
