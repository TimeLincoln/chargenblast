#!/bin/bash
# build-linux.sh [native_build.py arguments]: builds the native Linux port in the container (the whole project is mounted; your disc's
# files come from setup.sh). First time: docker build -t chargenblast-port port   (or podman build)
#   CONTAINER=podman|docker  IMAGE=name  MEMORY=4g  JOBS=1   (the defaults: podman, chargenblast-port, 4g, 1 job: slow, light on the machine)
set -euo pipefail
cd "$(dirname "$0")/.."
${CONTAINER:-podman} run --rm --init --network none --memory "${MEMORY:-4g}" -v "$PWD":/p -w /p "${IMAGE:-chargenblast-port}" \
    timeout 3000 python3 tools/A-port/native_build.py --jobs "${JOBS:-1}" "$@" </dev/null
