@echo off
rem A second copy of the game on this PC that plays through the first one (the host) over loopback.
rem Start BM95.EXE normally first, then this. Its log is bmport2.log.
set BMPORT_NET_HOST=127.0.0.1
set BMPORT_LOG=bmport2.log
start "" "%~dp0BM95.EXE"
