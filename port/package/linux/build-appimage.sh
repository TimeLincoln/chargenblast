#!/bin/bash
# build-appimage.sh VERSION OUTDIR: the Linux AppImage. Nothing of the game is packed: the launcher makes it from the player's own disc.
#   REPO   the repo's folder (default: three folders up from here)
#   TOOLS  its tools folder (dc-decomp-kickoff's, with this repo's edits: git-ignored; default REPO/tools)
#   SDL    SDL 3.2.x's source (git clone --branch release-3.2.10 https://github.com/libsdl-org/SDL)
#   BUILD  where it works (default REPO/build/appimage); IMAGE the build container (default localhost/chargenblast-appimage, made from Containerfile)
#   MEMORY 4g, JOBS 1: light on the machine
set -euo pipefail
version=${1:?usage: build-appimage.sh VERSION OUTDIR}
mkdir -p "${2:?usage: build-appimage.sh VERSION OUTDIR}"
out=$(cd "$2" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "${REPO:-$here/../../..}" && pwd)
tools=$(cd "${TOOLS:-$repo/tools}" && pwd)
sdl=$(cd "${SDL:?SDL: SDL 3.2.x source folder}" && pwd)
build=${BUILD:-$repo/build/appimage}
mkdir -p "$build"
image=${IMAGE:-localhost/chargenblast-appimage}
${CONTAINER:-podman} image exists "$image" || ${CONTAINER:-podman} build -q -t "$image" "$here" > /dev/null          # an image of the same recipe may be tagged by hand
# the same paths inside and outside would not matter here: nothing generated names a file
${CONTAINER:-podman} run --rm --init --memory "${MEMORY:-4g}" -v "$repo":/repo:ro -v "$tools":/tools:ro -v "$sdl":/sdl:ro \
    -v "$build":/build -v "$out":/out "$image" bash /repo/port/package/linux/inside.sh "$version" "${JOBS:-1}"
