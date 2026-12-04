#!/usr/bin/env bash
# headless.sh <command…>: runs the command inside a headless mutter, the parent compositor of the
# nested Hyprland instances the smoke test starts. Nothing appears on a screen and no seat is needed,
# so it works on a CI runner and in a container (with /dev/dri for the GPU).
#
# mutter, because Hyprland 0.57's Wayland backend needs wl_compositor 6 and xdg_wm_base 6: Weston 15
# and wlroots (Sway 1.12) offer 5. KWin (kwin_wayland --virtual) works too. mutter does not tile, so
# the nested outputs keep the size Hyprland gives them.
set -euo pipefail

export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/tmp/xdg-$(id -u)}
mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR"
logdir=${RUNNER_TEMP:-/tmp}/vdm-smoke
mkdir -p "$logdir"
socket="vdm-parent-$$"

unset WAYLAND_DISPLAY DISPLAY HYPRLAND_INSTANCE_SIGNATURE
dbus-run-session -- mutter --headless --wayland --no-x11 --virtual-monitor 7680x2160 \
    --wayland-display "$socket" >"$logdir/mutter.log" 2>&1 &
parent=$!
trap 'kill "$parent" 2>/dev/null; wait "$parent" 2>/dev/null || true' EXIT

for _ in $(seq 1 100); do
    [ -S "$XDG_RUNTIME_DIR/$socket" ] && break
    kill -0 "$parent" 2>/dev/null || { echo "mutter did not start:"; cat "$logdir/mutter.log"; exit 2; }
    sleep 0.1
done
[ -S "$XDG_RUNTIME_DIR/$socket" ] || { echo "mutter opened no socket $socket"; cat "$logdir/mutter.log"; exit 2; }

export WAYLAND_DISPLAY=$socket
"$@"
