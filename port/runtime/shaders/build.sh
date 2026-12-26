#!/bin/sh
# the Vulkan backend's shaders as SPIR-V in C arrays (gfx_vk.c includes them), and the filters' GLSL as C strings for the OpenGL
# backend (gfx_gl.c includes filter_body.inc): needs glslc
cd "$(dirname "$0")" || exit 1
glslc -mfmt=c -fshader-stage=vertex gfx.vert -o gfx_vert.inc && glslc -mfmt=c -fshader-stage=fragment gfx.frag -o gfx_frag.inc || exit 1
glslc -mfmt=c -fshader-stage=vertex filter.vert -o filter_vert.inc || exit 1
cat filter_head_vk.glsl filter_body.glsl > filter.frag.tmp && glslc -mfmt=c -fshader-stage=fragment filter.frag.tmp -o filter_frag.inc; r=$?
rm -f filter.frag.tmp
[ $r = 0 ] || exit 1
sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$/\\n"/' filter_body.glsl > filter_body.inc
