#!/bin/bash
# Runs in the container (build-appimage.sh): SDL, the launcher, the kit (the repo's files, Python, clang and opt, and the files a link needs), the AppImage.
set -euo pipefail
version=$1 jobs=$2
B=/build; APP=$B/AppDir; KIT=$APP/kit
rm -rf "$APP"; mkdir -p "$APP" "$KIT"

# ---- SDL 3 (the version the port was tried with), into a prefix of its own
if [ ! -f "$B/sdl-prefix/lib/libSDL3.so" ]; then
    cmake -S /sdl -B "$B/sdl-build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-23 -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
          -DSDL_INSTALL_DOCS=OFF -DCMAKE_INSTALL_PREFIX="$B/sdl-prefix" > "$B/sdl-configure.log" 2>&1 || { tail -20 "$B/sdl-configure.log"; exit 1; }
    cmake --build "$B/sdl-build" --parallel "$jobs" > "$B/sdl-build.log" 2>&1 || { tail -20 "$B/sdl-build.log"; exit 1; }
    cmake --install "$B/sdl-build" > /dev/null
fi
mkdir -p "$KIT/sdl"
cp -a "$B"/sdl-prefix/lib/libSDL3.so* "$KIT/sdl/"

# ---- the launcher: it finds the kit beside it, SDL in kit/sdl
L=/repo/port/package/launcher
clang-23 -std=gnu11 -O2 -I"$B/sdl-prefix/include" "$L"/launcher.c "$L"/make.c "$L"/menu_font.c "$L"/menu_look.c -o "$APP/launcher" \
    -L"$B/sdl-prefix/lib" -lSDL3 -Wl,-rpath,'$ORIGIN/kit/sdl'
ln -s launcher "$APP/AppRun"

# ---- the kit: the repo's files, and the program that makes the game from them
python3 /repo/port/package/make_kit.py /repo /tools "$KIT/tree"
cp /repo/port/package/make_game.py "$KIT/"
echo "$version" > "$KIT/ID"

# ---- Python: its folders beside its program, so that it finds its library by itself
mkdir -p "$KIT/python/bin" "$KIT/python/lib" "$KIT/lib"
cp /usr/bin/python3.10 "$KIT/python/bin/python3"
cp -a /usr/lib/python3.10 "$KIT/python/lib/python3.10"
rm -rf "$KIT"/python/lib/python3.10/{test,idlelib,tkinter,turtledemo,ensurepip,distutils,lib2to3} "$KIT"/python/lib/python3.10/config-*
find "$KIT/python" -name __pycache__ -prune -exec rm -rf {} +

# ---- clang, opt, nm and objcopy of LLVM 23, with the headers clang has of its own, and ld.lld
mkdir -p "$KIT/llvm/bin" "$KIT/llvm/lib/clang"
for p in clang-23 opt llvm-nm llvm-objcopy lld; do cp -L /usr/lib/llvm-23/bin/$p "$KIT/llvm/bin/$p"; done
ln -s clang-23 "$KIT/llvm/bin/clang"; ln -s clang-23 "$KIT/llvm/bin/clang++"; ln -s lld "$KIT/llvm/bin/ld.lld"
cp -a /usr/lib/llvm-23/lib/clang/23 "$KIT/llvm/lib/clang/23"

# ---- the libraries those programs need, but not the system's own (the C library, the C++ library, the graphics libraries)
skip='^(linux-vdso|ld-linux|libc\.|libm\.|libdl\.|libpthread\.|librt\.|libutil\.|libstdc\+\+|libgcc_s|libGL|libEGL|libX|libwayland|libdrm|libgbm)'
for f in "$KIT"/llvm/bin/clang-23 "$KIT"/llvm/bin/opt "$KIT"/llvm/bin/llvm-nm "$KIT"/llvm/bin/llvm-objcopy "$KIT"/llvm/bin/lld "$KIT"/python/bin/python3; do
    ldd "$f" | awk '/=> \//{print $1, $3}' | while read -r name path; do
        echo "$name" | grep -Eq "$skip" && continue
        [ -e "$KIT/lib/$name" ] || cp -L "$path" "$KIT/lib/$name"
    done
done

# ---- what compiling and linking the runtime needs: the headers and libraries, from the system and from SDL (kit/sysroot)
S=$KIT/sysroot
mkdir -p "$S/usr/lib/x86_64-linux-gnu" "$S/usr/lib/gcc/x86_64-linux-gnu" "$S/usr/local"
cp -a /usr/include "$S/usr/include"
cp -a /usr/lib/gcc/x86_64-linux-gnu/12 "$S/usr/lib/gcc/x86_64-linux-gnu/12"
for f in crt1.o crti.o crtn.o Scrt1.o gcrt1.o libc.so libc_nonshared.a libm.so libmvec.so libmvec.a libm.a libc.a libdl.a libpthread.a librt.a libutil.a \
         libc.so.6 libm.so.6 libmvec.so.1 libdl.so.2 libpthread.so.0 librt.so.1 libGL.so; do
    [ -e "/usr/lib/x86_64-linux-gnu/$f" ] && cp -a "/usr/lib/x86_64-linux-gnu/$f" "$S/usr/lib/x86_64-linux-gnu/"
done
cp -aL /usr/lib/x86_64-linux-gnu/libGL.so.1 "$S/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -L /lib/x86_64-linux-gnu/libc.so.6 /lib/x86_64-linux-gnu/libm.so.6 "$S/usr/lib/x86_64-linux-gnu/" 2>/dev/null || true
cp -L /lib/x86_64-linux-gnu/libgcc_s.so.1 /lib/x86_64-linux-gnu/libstdc++.so.6 "$S/usr/lib/x86_64-linux-gnu/"       # for the link only: the game uses the system's
mkdir -p "$S/lib64"
ln -s usr/lib "$S/lib"          # as on the system: the linker scripts name /lib/x86_64-linux-gnu/...
cp -L /lib64/ld-linux-x86-64.so.2 "$S/lib64/"
cp -a "$B/sdl-prefix/include" "$S/usr/local/include"; cp -a "$B/sdl-prefix/lib" "$S/usr/local/lib"
# libstdc++ of the compiler's own folder: the link finds it there
cp -aL /usr/lib/x86_64-linux-gnu/libstdc++.so.6 "$S/usr/lib/gcc/x86_64-linux-gnu/12/libstdc++.so" 2>/dev/null || true

# ---- the compilers the build calls: clang for the system, with the kit's headers and libraries
for n in cc:clang c++:clang++; do
    cat > "$KIT/${n%%:*}" <<EOF
#!/bin/sh
K=\$(cd "\$(dirname "\$0")" && pwd)
exec "\$K/llvm/bin/${n##*:}" --sysroot="\$K/sysroot" --gcc-install-dir="\$K/sysroot/usr/lib/gcc/x86_64-linux-gnu/12" -fuse-ld=lld \\
     -B"\$K/llvm/bin" -isystem "\$K/sysroot/usr/local/include" -L"\$K/sysroot/usr/local/lib" "\$@"
EOF
    chmod 755 "$KIT/${n%%:*}"
done
cat > "$KIT/env.txt" <<'EOF'
# the programs the build calls, and where they are (@KIT@ is this folder)
CC=@KIT@/cc
CXX=@KIT@/c++
OPT=@KIT@/llvm/bin/opt
NM=@KIT@/llvm/bin/llvm-nm
OBJCOPY=@KIT@/llvm/bin/llvm-objcopy
# lld has no -Ttext-segment: its --image-base puts the program at the same address
PORT_LINK_BASE=-Wl,--image-base=0x60000000
EOF

# ---- the entry for the desktop, and the icon
cp /repo/port/package/linux/chargenblast.desktop /repo/port/package/linux/chargenblast.svg "$APP/"
export ARCH=x86_64 VERSION="$version"
/appimagetool --appimage-extract-and-run --no-appstream "$APP" "/out/Chargenblast-$version-x86_64.AppImage" > "$B/package.log" 2>&1 || { tail -20 "$B/package.log"; exit 1; }
du -sh "$KIT"/* | sort -h | tail -8
ls -l "/out/Chargenblast-$version-x86_64.AppImage"
