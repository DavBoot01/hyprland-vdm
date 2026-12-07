#!/usr/bin/env bash
# run.sh: installs the plugin with hyprpm in a container, as a user would (see in-container.sh).
# Needs podman, a GPU (/dev/dri) and the network (hyprpm fetches Hyprland's sources).
set -euo pipefail
root=$(cd "$(dirname "$0")/../../.." && pwd)
podman build -q -t vdm-smoke "$root/dbg/runner" >/dev/null
podman build -q -t vdm-hyprpm "$root/dbg/runner/hyprpm" >/dev/null
exec podman run --rm --device /dev/dri --userns=keep-id --security-opt label=disable \
    -v "$root:/src:ro" vdm-hyprpm /src/dbg/runner/headless.sh /src/dbg/runner/hyprpm/in-container.sh
