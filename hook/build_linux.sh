#!/bin/bash
# Builds hook/build/linux/bmport: the standalone engine (stage 2.8d) as a native i386 Linux ELF, from the same sources
# as hook\build_exe.bat (BMPORT_STANDALONE), against the i386 SDL2 and GL (multiarch: libsdl2-dev:i386, libgl-dev:i386).
# Run inside WSL (or any i386-capable Linux) from the repository:   wsl -e bash hook/build_linux.sh [tests] [-j N]
#   tests: also test/build/linux/net_test and sdl_input_test (the platform API's tests that make sense on Linux)
# NASM: nasm on PATH, else the Windows one (%LOCALAPPDATA%\bin\NASM\nasm.exe, run through WSL interop), -f elf32.
#
# The flags, and why:
#   -m32 -march=i686           the game is 32-bit; i686 for cmov etc. (nothing the game's own code needs)
#   -mfpmath=387 -mno-sse      x87 maths only, as MSVC's /arch:IA32 (the x87 control word is the game's: 0x127f)
#   -fno-pic -no-pie           the game's addresses are absolute (0x400000..0x4b3000); a fixed executable at the
#                              i386 default 0x08048000 leaves that range free for BM95.EXE
#   -fno-strict-aliasing       the rewrites read the game's memory through casts (G(type, addr))
#   -fwrapv                    signed arithmetic wraps, as the Watcom code and MSVC's output do
#   -fno-delete-null-pointer-checks   the game's own null pointers are real addresses to it (MSVC never assumes)
#   -fno-stack-protector -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fcf-protection=none -fno-stack-clash-protection
#                              Ubuntu's hardening defaults off: the rewrites copy past fields as the original did
#                              (bit for bit), which fortify would abort
#   (GCC's 16-byte stack alignment stays: code entered from game addresses -- watcom_gcc.h's thunks -- realigns ESP)
#   -no-pie -Wl,-Ttext-segment=0x08048000   the i386 default, said: the image's 0x400000..0x4b3000 below it stays free
set -e
SCRIPT="$(readlink -f "$0")"
cd "$(dirname "$0")"
HOOK="$PWD"
OUT="$HOOK/build/linux"
JOBS=$(nproc 2>/dev/null || echo 4)
TESTS=0
while [ $# -gt 0 ]; do
    case "$1" in
        tests) TESTS=1 ;;
        -j) JOBS="$2"; shift ;;
        *) echo "build_linux.sh: unknown argument $1" >&2; exit 2 ;;
    esac
    shift
done
mkdir -p "$OUT"

if command -v nasm >/dev/null 2>&1; then
    NASM=nasm
else
    WINLOCAL=$(cmd.exe /c "echo %LOCALAPPDATA%" 2>/dev/null | tr -d '\r')
    NASM=$(wslpath "$WINLOCAL" 2>/dev/null)/bin/NASM/nasm.exe
    [ -x "$NASM" ] || NASM=/mnt/c/Users/$USER/AppData/Local/bin/NASM/nasm.exe
fi
[ -x "$NASM" ] || command -v "$NASM" >/dev/null 2>&1 || { echo "build_linux.sh: no NASM (nasm, or the Windows nasm.exe)" >&2; exit 1; }

CXX=${CXX:-g++}
SDL_CFLAGS="-I/usr/include/SDL2 -D_REENTRANT"
INCLUDES="-I$HOOK/linux"     # the Win32 / DirectX subset the host code needs (hook/linux/windows.h ...)
CXXFLAGS="-m32 -march=i686 -mfpmath=387 -mno-sse -O2 -std=c++17 -fno-pic -fno-strict-aliasing -fwrapv \
 -fno-delete-null-pointer-checks -fno-stack-protector -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fcf-protection=none \
 -fno-stack-clash-protection -Wall -Wno-sign-compare -Wno-format -Wno-delete-non-virtual-dtor -Wno-unused-function $INCLUDES $SDL_CFLAGS"
# (-Wno-format: the host code prints DWORDs with %lu, as MSVC's `unsigned long` wants; on i386 Linux both are 32 bits.
#  -Wno-delete-non-virtual-dtor: the COM fakes; -Wno-unused-function: the helpers in headers -- as MSVC at /W3)
LDFLAGS="-m32 -no-pie -Wl,-Ttext-segment=0x08048000 -Wl,-z,noexecstack"
LIBS="-lSDL2 -lGL -lpthread -ldl -lm"

# the assembly
(cd "$HOOK" && "$NASM" -f elf32 -o build/linux/x87_math.o x87_math.asm && "$NASM" -f elf32 -o build/linux/gnw_asm.o gnw_asm.asm)

# the C++: every source, its object rebuilt when it or any header is newer
SRCS="standalone.cpp bmport.cpp display.cpp input.cpp net.cpp audio.cpp session.cpp port.cpp osreplay.cpp \
 plat_kernel32.cpp plat_winmm.cpp plat_net.cpp plat_user32.cpp linux/win32.cpp $(cd "$HOOK" && ls rw_*.cpp)"
NEWEST_H=$(ls -t "$HOOK"/*.h "$HOOK"/*.inc "$HOOK"/linux/*.h | head -1)
compile() {
    local src="$1" obj="$OUT/$(basename "${1%.cpp}").o"
    if [ ! -f "$obj" ] || [ "$HOOK/$src" -nt "$obj" ] || [ "$NEWEST_H" -nt "$obj" ] || [ "$SCRIPT" -nt "$obj" ]; then
        $CXX $CXXFLAGS -DBMPORT_STANDALONE -c "$HOOK/$src" -o "$obj" || { echo "FAILED: $src" >&2; return 1; }
    fi
}
export -f compile
export CXX CXXFLAGS HOOK OUT NEWEST_H SCRIPT
printf '%s\n' $SRCS | xargs -P "$JOBS" -I{} bash -c 'compile {}'
OBJS=""
for s in $SRCS; do OBJS="$OBJS $OUT/$(basename "${s%.cpp}").o"; done
$CXX $LDFLAGS -o "$OUT/bmport" $OBJS "$OUT/x87_math.o" "$OUT/gnw_asm.o" $LIBS -Wl,-Map,"$OUT/bmport.map"
# the game's range must be free: no LOAD segment of the ELF below 0x4b3000
if command -v readelf >/dev/null 2>&1; then
    LOW=$(readelf -lW "$OUT/bmport" | awk '$1 == "LOAD" { print $3 }' | sort | head -1)
    if [ $((LOW)) -lt $((0x4b3000)) ]; then echo "build_linux.sh: bmport loads at $LOW, inside BM95.EXE's range" >&2; exit 1; fi
fi
echo "built $OUT/bmport"

if [ "$TESTS" = 1 ]; then
    T="$HOOK/../test"
    mkdir -p "$T/build/linux"
    $CXX $CXXFLAGS -DPLAT_STANDALONE -o "$T/build/linux/net_test" "$T/net_test.cpp" "$HOOK/plat_net.cpp" \
        "$HOOK/plat_kernel32.cpp" "$HOOK/plat_winmm.cpp" $LDFLAGS $LIBS
    $CXX $CXXFLAGS -DPLAT_STANDALONE -o "$T/build/linux/sdl_input_test" "$T/sdl_input_test.cpp" "$HOOK/plat_user32.cpp" \
        "$HOOK/plat_kernel32.cpp" "$HOOK/plat_winmm.cpp" "$HOOK/linux/win32.cpp" $LDFLAGS $LIBS
    echo "built $T/build/linux/net_test, sdl_input_test"
fi
