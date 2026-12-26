#!/bin/bash
# make-package.sh VERSION OUTDIR: the Windows package (a folder, and a zip of it). Nothing of the game is in it: the launcher makes it from the player's own disc.
#   REPO     the repo's folder (default: three folders up from here)
#   TOOLS    its tools folder (default REPO/tools)
#   SDK_WIN  SDL 3's x86_64-w64-mingw32 folder (its mingw development package)
#   EXE      the folder make_exe.sh wrote (chargenblast.exe, made/)
#   PYTHON   an embeddable Python 3.11 for Windows, unpacked (python.exe, python311.dll, python311.zip, python311._pth)
#   LLVM     LLVM's Windows release, unpacked (bin/clang.exe, opt.exe, llvm-nm.exe, llvm-objcopy.exe; lib/clang/<n>/include)
#   HEADERS  the C library's headers for the game's own code (a Linux /usr/include): the game's C is compiled for x32 Linux and linked by block.py
# Needs mingw-w64's gcc and zip. Only tried under wine.
set -euo pipefail
version=${1:?usage: make-package.sh VERSION OUTDIR}
mkdir -p "${2:?usage: make-package.sh VERSION OUTDIR}"
out=$(cd "$2" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "${REPO:-$here/../../..}" && pwd)
tools=$(cd "${TOOLS:-$repo/tools}" && pwd)
sdl=$(cd "${SDK_WIN:?SDK_WIN: the x86_64-w64-mingw32 folder}" && pwd)
exe=$(cd "${EXE:?EXE: the folder make_exe.sh wrote}" && pwd)
py=$(cd "${PYTHON:?PYTHON: an embeddable Python for Windows, unpacked}" && pwd)
llvm=$(cd "${LLVM:?LLVM: the Windows release of LLVM, unpacked}" && pwd)
headers=$(cd "${HEADERS:?HEADERS: a Linux /usr/include}" && pwd)
name=Chargenblast-$version-windows-x86_64
P=$out/$name
rm -rf "$P"; mkdir -p "$P/kit"
K=$P/kit
L=$repo/port/package/launcher

# the launcher: it finds the kit beside it
x86_64-w64-mingw32-gcc -std=gnu11 -O2 -mwindows -I"$sdl/include" "$L"/launcher.c "$L"/make.c "$L"/menu_font.c "$L"/menu_look.c -o "$P/Chargenblast.exe" -L"$sdl/lib" -lSDL3
cp "$sdl/bin/SDL3.dll" "$P/"

# the kit
python3 "$repo/port/package/make_kit.py" "$repo" "$tools" "$K/tree"
cp "$repo/port/package/make_game.py" "$K/"
echo "$version" > "$K/ID"
cp -r "$py" "$K/python"
mkdir -p "$K/llvm/bin" "$K/llvm/lib/clang"
for f in clang opt llvm-nm llvm-objcopy; do cp "$llvm/bin/$f.exe" "$K/llvm/bin/"; done
cp -r "$llvm"/lib/clang/* "$K/llvm/lib/clang/"
# the headers of the game's own code: clang reads the config beside it
mkdir -p "$K/sysroot/usr"
cp -r "$headers" "$K/sysroot/usr/include"
echo '--sysroot=<CFGDIR>/../../sysroot' > "$K/llvm/bin/clang.cfg"
mkdir -p "$K/win" "$K/made"
cp "$exe/chargenblast.exe" "$K/win/"; cp "$sdl/bin/SDL3.dll" "$K/win/"
cp "$exe"/made/* "$K/made/"
cat > "$K/env.txt" <<'EOF'
# the programs the build calls, and where they are (@KIT@ is this folder)
CC=@KIT@/llvm/bin/clang.exe
CXX=@KIT@/llvm/bin/clang.exe
OPT=@KIT@/llvm/bin/opt.exe
NM=@KIT@/llvm/bin/llvm-nm.exe
OBJCOPY=@KIT@/llvm/bin/llvm-objcopy.exe
EOF
cat > "$P/README.txt" <<'EOF'
Charge 'N Blast for Windows (untested on Windows: only run under wine so far).
Start Chargenblast.exe and point it at your own disc image of the game (.gdi or .cue). It makes the game on your machine (a few minutes) and plays it.
Nothing of the game is in this folder. Source and licence (GPL-3.0): https://github.com/TimeLincoln/chargenblast
EOF
rm -f "$out/$name.zip"
(cd "$out" && zip -qr -9 "$name.zip" "$name")
du -sh "$K"/* | sort -h | tail -6; ls -l "$out/$name.zip"
