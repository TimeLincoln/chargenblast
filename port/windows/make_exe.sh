#!/bin/bash
# make_exe.sh SDL OUT: OUT/chargenblast.exe (the runtime and its launcher) and OUT/made (runtime.sym and needs.txt, for block.py), with
# mingw-w64's gcc. SDL: the x86_64-w64-mingw32 folder of SDL's mingw package.
set -euo pipefail
cd "$(dirname "$0")/../.."
SDL=$1 OUT=$2 T=x86_64-w64-mingw32 O=$2/obj
rm -rf "$O"; mkdir -p "$O" "$OUT/made"
# the game passes its arguments as on Linux, and so does the runtime; what Windows' and SDL's headers declare is Windows' (include/win.h)
MS='__attribute__((ms_abi))' F=(-std=gnu11 -O2 -g -Wall -mabi=sysv -mno-red-zone -fno-builtin -minline-all-stringops -fno-strict-aliasing)
for n in __cdecl _cdecl __stdcall _stdcall SDLCALL; do F+=(-U$n "-D$n=$MS"); done
F+=(-Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Wno-unused-value -Wno-unused-variable -Wno-unused-function -Wno-parentheses -D__MINGW_USE_VC2005_COMPAT -D_WIN64=1 -D__MINGW64__=1 -DWIN64=1)      # gcc names only 32-bit Windows with -mabi=sysv
F+=(-Iport/windows/include -include win.h -Iport/runtime -Iport/third_party/sa_numeric -Iport/third_party/vulkan -Iport/third_party/gekkonet/include
    -Iport/third_party/monocypher "-I$SDL/include" -DGEKKONET_STATIC -DGEKKONET_NO_ASIO -DGEKKONET_ABI_MS)
F+=('-DPORT_NAME="disc"' '-DPORT_TITLE="disc"' -DPORT_ASPECT_W=4 -DPORT_ASPECT_H=3 -DSDL_GL_CreateContext=os_gl_context)
jobs=()
slot() { while [ "$(jobs -rp | wc -l)" -ge ${JOBS:-4} ]; do wait -n || true; done; }      # four compiles at a time: the machine stays usable
for f in port/runtime/*.c port/third_party/sa_numeric/math.c port/third_party/monocypher/monocypher.c port/windows/load.c; do
    m=main; case $f in */runner.c) m=port_main;; esac
    slot; $T-gcc "${F[@]}" -Dmain=$m -c $f -o "$O/rt_$(basename $f .c).o" & jobs+=($!)
done
for f in os launch gl; do slot; $T-gcc -O2 -g -Wall -Wno-array-bounds "-I$SDL/include" -c port/windows/$f.c -o "$O/$f.o" & jobs+=($!); done
# GekkoNet: C++ with Windows' own convention (the runtime names that for what crosses, gekkonet.h's GEKKONET_ABI_MS)
G=port/third_party/gekkonet
for f in $G/src/*.cpp; do slot; $T-g++ -std=c++20 -O2 -w -DNDEBUG -DGEKKONET_STATIC -DGEKKONET_NO_ASIO -I$G/include -I$G/include/private -I$G/thirdparty -c $f -o "$O/gk_$(basename $f .cpp).o" & jobs+=($!); done
$T-gcc -c port/windows/os.S -o "$O/os_s.o"
wait
for f in "$O"/rt_*.o; do $T-objcopy --redefine-sym memcpy=os_memcpy --redefine-sym memset=os_memset --redefine-sym memmove=os_memmove "$f"; done

# what the runtime takes from the game: its names that nothing here has
names() { $T-nm "$@" | awk 'NF==3 && $2 ~ /[TDBRC]/{print $3}' | sort -u; }
wants() { $T-nm -u "$@" | awk 'NF==2{print $2}' | sort -u; }
names "$O"/*.o > "$O/have"
wants "$O"/rt_*.o | comm -23 - "$O/have" > "$O/want"
{ awk '$1=="F"{print $4}' functions.txt; echo game_main; grep '^__real_' "$O/want" || true; } | sort -u | comm -12 - "$O/want" > "$OUT/made/needs.txt"
{ echo '.text'; i=0
  while read -r n; do echo ".globl $n; $n: jmp *port_needs+$((i*8))(%rip)"; i=$((i+1)); done < "$OUT/made/needs.txt"
  echo ".section .bss; .globl port_needs; .balign 8; port_needs: .zero $((i*8+8))"; echo ".section .rdata,\"dr\"; .globl port_needs_count; .balign 4; port_needs_count: .long $i"; } > "$O/needs.S"
# OpenGL: what opengl32.dll itself does not have
$T-nm "$($T-gcc -print-file-name=libopengl32.a)" 2>/dev/null | awk '$2=="T"{print $3}' | sort -u > "$O/gl11"
grep -E '^gl[A-Z]' "$O/want" | comm -23 - "$O/gl11" > "$O/glnew"
{ echo '.text'; i=0
  while read -r n; do echo ".globl $n; $n: jmp *gl_at+$((i*8))(%rip)"; i=$((i+1)); done < "$O/glnew"
  echo ".section .bss; .globl gl_at; .balign 8; gl_at: .zero $((i*8+8))"; echo '.data; .globl gl_name; .balign 8; gl_name:'; sed 's/.*/.quad s_&/' "$O/glnew"; echo '.quad 0'
  sed 's/.*/s_&: .asciz "&"/' "$O/glnew"; } > "$O/glnew.S"
$T-gcc -c "$O/needs.S" -o "$O/needs.o"; $T-gcc -c "$O/glnew.S" -o "$O/glnew.o"

cp port/windows/chargenblast.manifest "$O/"
printf '1 24 "chargenblast.manifest"\n' > "$O/chargenblast.rc"; (cd "$O" && $T-windres chargenblast.rc -o res.o)
# one place in memory, below 4 GB and near the game's: its words hold addresses
$T-g++ -static -mwindows -Wl,--image-base,0x50000000,--disable-dynamicbase,--disable-high-entropy-va,--disable-reloc-section,--no-insert-timestamp -Wl,-Map,"$O/map" \
    "$O"/*.o -o "$OUT/chargenblast.exe" "$SDL/lib/libSDL3.dll.a" -lopengl32 -lwinmm -lws2_32 -liphlpapi
$T-nm "$OUT/chargenblast.exe" | awk 'NF==3 && $2 ~ /[TDBR]/{print $1, $3}' > "$O/all.sym"
names "$O"/rt_*.o "$O/os_s.o" | awk 'NR==FNR{n[$1]; next} $2 in n' - "$O/all.sym" | grep -v ' port_main$' > "$OUT/made/runtime.sym"
$T-strip --strip-debug "$OUT/chargenblast.exe"
wc -l "$OUT"/made/*; ls -la "$OUT/chargenblast.exe"
