# Art for the control guide

Public domain (CC0) drawings, rasterised once by `make_art.py` into `runtime/art_data.c`:

- `pad.svg`: the Xbox One pad from "8th gen console vector gamepad collection" (OpenGameArt, CC0; readme beside it), with
  its fills taken out and its strokes recoloured.
- `keyboard_*_outline.svg`, `mouse_*.svg`: Kenney's Input Prompts 1.5 (CC0; `Kenney-License.txt`).

`python3 port/art/make_art.py` rewrites `runtime/art_data.c` (needs `rsvg-convert` and Pillow; the build needs neither).
