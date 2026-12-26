#!/bin/bash
# Packages the native i386 build (hook/build/linux/bmport, from build_linux.sh) as a tarball: the binary, the 32-bit
# libraries it needs from the build machine, a launcher and a readme. Nothing from the game: the player points it at
# their own Atomic Bomberman folder. Run under WSL / Linux from the repository:  bash hook/package_linux.sh
#
# Bundled: every library ldd lists except the C library and loader (they must match the kernel interface) and the
# OpenGL stack (it must match the player's GPU driver): those come from the system's i386 packages.
set -e
cd "$(dirname "$0")/.."
bin=hook/build/linux/bmport
[ -x "$bin" ] || { echo "no $bin: run hook/build_linux.sh first"; exit 1; }
name=atomic-bomberman-port-linux-i386
out=dist/$name
rm -rf "$out"; mkdir -p "$out/lib"
cp "$bin" "$out/bmport"
system_lib='^(linux-gate|ld-linux|libc|libm|libdl|libpthread|librt|libresolv|libGL|libGLX|libGLdispatch|libEGL|libgbm|libdrm|libglapi|libnvidia)[.-]'
ldd "$bin" | awk '/=> \//{print $1, $3}' | while read soname path; do
    if echo "$soname" | grep -Eq "$system_lib"; then continue; fi
    cp -L "$path" "$out/lib/$soname"
done
cat > "$out/bomberman" <<'EOF'
#!/bin/sh
# Atomic Bomberman, native port. Usage: ./bomberman [path to the game folder holding BM95.EXE]
# (default: the folder given in bmport.ini next to this script, else the current folder)
here="$(cd "$(dirname "$0")" && pwd)"
export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
if [ -n "$1" ]; then exec "$here/bmport" --game "$1"; fi
exec "$here/bmport"
EOF
chmod +x "$out/bomberman" "$out/bmport"
cp LICENSE "$out/LICENSE.txt"
cat > "$out/README.txt" <<'EOF'
Atomic Bomberman -- native Linux port (i386)

You need your own copy of Atomic Bomberman (version 1.0, BM95.EXE). Nothing from the game is included here.

Run:   ./bomberman /path/to/your/Atomic Bomberman folder
       (or put  [standalone]  game=/path/to/the/folder  in a bmport.ini next to this file and run ./bomberman)

The game's settings (bmport.ini) and log (bmport.log) live in the game folder, as with the Windows port.

It needs glibc 2.43 or newer (such as Ubuntu 26.04).

What the system must provide (32-bit packages; on Debian / Ubuntu enable them with
`sudo dpkg --add-architecture i386 && sudo apt update`):
  - the C library:      libc6:i386
  - OpenGL drivers:     libgl1:i386 and libgl1-mesa-dri:i386 (or your GPU vendor's 32-bit driver)
Everything else it uses (SDL2, X11 / Wayland, PulseAudio / ALSA, the C++ runtime) is in lib/.

Serial and modem play are not available; network play is IPX carried over UDP (port 25669) and works between
this build and the Windows port.
EOF
tar -C dist -czf "dist/$name.tar.gz" "$name"
echo "dist/$name.tar.gz:"; ls "$out/lib" | tr '\n' ' '; echo; du -h "dist/$name.tar.gz" | cut -f1
