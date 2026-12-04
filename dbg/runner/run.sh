#!/usr/bin/env bash
# run.sh [smoke flags…]: runs the unit and smoke tests in the vdm-smoke container (podman), with
# nothing on the screen and nothing touched outside the container but the output directory
# ($VDM_SMOKE_OUT, default build/smoke). The checkout is mounted read-only; only the GPU is shared.
set -euo pipefail

root=$(cd "$(dirname "$0")/../.." && pwd)
out=${VDM_SMOKE_OUT:-$root/build/smoke}
mkdir -p "$out"
podman build -q -t vdm-smoke "$root/dbg/runner" >/dev/null
exec podman run --rm --device /dev/dri --userns=keep-id --security-opt label=disable \
    -v "$root:/src:ro" -v "$out:/out" vdm-smoke /src/dbg/runner/in-container.sh "$@"
