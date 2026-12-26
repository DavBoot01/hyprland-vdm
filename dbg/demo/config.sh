#!/usr/bin/env bash
# Puts the demo's vdm configuration in place of yours, or yours back.
# Usage: config.sh on|off|status
#
# Your Hyprland configuration loads ~/.config/hypr/conf/vdm.lua (require("conf.vdm")). `on` keeps it as
# vdm.lua.pre-demo and puts dbg/demo/vdm-demo.lua there; `off` puts yours back. Both reload Hyprland.
# `on` refuses when a copy is already kept, so yours is never overwritten.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
conf="${VDM_DEMO_CONF:-${XDG_CONFIG_HOME:-$HOME/.config}/hypr/conf/vdm.lua}"
kept="$conf.pre-demo"

case "${1:-}" in
  on)
    [[ -e "$kept" ]] && { echo "config.sh: $kept already exists: the demo is on, or run off first" >&2; exit 1; }
    [[ -d "${XDG_DATA_HOME:-$HOME/.local/share}/vdm-demo/wallpapers" ]] || "$here/wallpapers.sh" > /dev/null
    mv "$conf" "$kept"
    cp "$here/vdm-demo.lua" "$conf"
    hyprctl reload > /dev/null
    echo "config.sh: the demo's configuration is on; yours is $kept"
    ;;
  off)
    [[ -e "$kept" ]] || { echo "config.sh: no $kept: the demo is not on" >&2; exit 1; }
    mv "$kept" "$conf"
    hyprctl reload > /dev/null
    echo "config.sh: your configuration is back"
    ;;
  status)
    [[ -e "$kept" ]] && echo on || echo off
    ;;
  *)
    echo "usage: config.sh on|off|status" >&2
    exit 2
    ;;
esac
