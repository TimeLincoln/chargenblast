# Windows build

`chargenblast.exe` is the port's runtime built with mingw-w64's gcc; the game's own code (built from your disc by the Linux build's
tools) is linked into `chargenblast.block`, which the exe loads. The block holds game code: make it on your machine, never share it.

1. `make_exe.sh SDL OUT`: SDL is the `x86_64-w64-mingw32` folder of SDL 3's mingw development package; OUT gets `chargenblast.exe` and `made/`.
   Needs mingw-w64 (gcc and g++). `JOBS=1 make_exe.sh ...` compiles one file at a time (the default is four).
2. `block.py --runtime OUT/made` in the Linux build's container (it links the game's objects, so run the Linux build first): makes
   `build/native-windows/disc`. Copy it as `chargenblast.block` beside the exe.
3. Beside the exe too: `SDL3.dll` and the data folder (`--data DIR`). `chargenblast.exe --data data` runs it.

Only tried under wine so far.
