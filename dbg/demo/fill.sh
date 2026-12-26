#!/usr/bin/env bash
# Opens the demo's filler windows on their desktops and monitors, or closes them again.
# Usage: fill.sh open|close
#
# Every window is opened with `vdctl exec`, so it lands on its desktop and monitor without switching the
# view. Terminals are kitty with the class vdm-demo; the browsers are Chromium with an empty profile of
# their own under $XDG_RUNTIME_DIR/vdm-demo, so no bookmark, history or account is on the screen. `close`
# closes those windows only, and removes the profiles.
#
# Environment: VDM_DEMO_LEFT, VDM_DEMO_RIGHT as in record.sh (default DP-4, DP-3).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
left="${VDM_DEMO_LEFT:-DP-4}"
right="${VDM_DEMO_RIGHT:-DP-3}"
profiles="${XDG_RUNTIME_DIR:-/tmp}/vdm-demo"

# exec <desktop> <output> <command…>: the command runs with /bin/sh -c, its windows open there.
exec_on() {
  local desktop="$1" output="$2"
  shift 2
  local command="$*"
  hyprctl -j vdctl "$(python3 -c 'import json,sys; print(json.dumps({"op": "exec", "desktop": int(sys.argv[1]), "output": sys.argv[2], "command": sys.argv[3]}))' "$desktop" "$output" "$command")" > /dev/null
  sleep 0.8
}
term() { local d="$1" o="$2"; shift 2; exec_on "$d" "$o" "kitty --class vdm-demo -o font_size=13 --directory '$root' $*"; }
# A shell whose prompt says nothing of the user or the machine, after a command or alone.
neutral="env PS1=\"\$ \" bash --norc --noprofile"
web() {
  local d="$1" o="$2" name="$3" url="$4"
  mkdir -p "$profiles/$name"
  exec_on "$d" "$o" "chromium --user-data-dir='$profiles/$name' --no-first-run --no-default-browser-check --new-window '$url'"
  sleep 1.5
}

case "${1:-}" in
  open)
    # 1 Main
    # The window scenes 2 and 5 start from, found by its class
    exec_on 1 "$left" "kitty --class vdm-demo-main -o font_size=13 --directory '$root' nvim -R README.md"
    term 1 "$right" "less -N src/hypr/HyprlandUtils.cpp"
    # 2 Web
    web 2 "$left" web-left "https://github.com/DavBoot01/hyprland-vdm"
    web 2 "$right" web-right "https://hypr.land/"
    # 3 Code, master: an editor and two terminals on the left, the history on the right
    term 3 "$left" "nvim -R src/manager/VirtualDesktopManager.cpp"
    term 3 "$left" "sh -c 'git log --oneline --graph --color=always | head -40; exec $neutral'"
    term 3 "$left" "sh -c 'ls --color=always src src/*; exec $neutral'"
    term 3 "$right" "sh -c 'git log --format=\"%h %s\" --stat --color=always -3; exec $neutral'"
    # 4 Chat: a clock
    term 4 "$left" "-o font_size=40 sh -c 'while :; do printf \"\\033[2J\\033[H\\n  %s\" \"\$(date +%H:%M:%S)\"; sleep 1; done'"
    # 5 Media, monocle: a page full width
    web 5 "$left" media "https://en.wikipedia.org/wiki/Virtual_desktop"
    # The floating window of scene 6
    exec_on 1 "$left" "kitty --class vdm-demo-clock -o font_size=28 sh -c 'while :; do printf \"\\033[2J\\033[H %s\" \"\$(date +%H:%M:%S)\"; sleep 1; done'"
    echo "fill.sh: the filler windows are open"
    ;;
  close)
    # Each terminal is a kitty of its own: ending it closes its window.
    hyprctl -j clients | python3 -c 'import json,sys; [print(c["pid"]) for c in json.load(sys.stdin) if c["class"].startswith("vdm-demo")]' |
      while read -r p; do kill "$p" 2> /dev/null || true; done
    pkill -f -- "--user-data-dir=$profiles/" 2> /dev/null || true
    sleep 1
    rm -rf "$profiles"
    echo "fill.sh: the filler windows are closed"
    ;;
  *)
    echo "usage: fill.sh open|close" >&2
    exit 2
    ;;
esac
