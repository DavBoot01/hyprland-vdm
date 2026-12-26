#!/usr/bin/env bash
# Records one scene of the demos (README.md in this folder): each monitor with wf-recorder while the scene's
# actions run, then the monitors side by side as an MP4, a WebM and a GIF.
#
# Usage: record.sh <scene> [--only]
#   scene   1–8, as in README.md (9, sessions, is recorded by hand)
#   --only  record, without making the WebM and the GIF (make.sh does them later)
#
# The scenes act through hyprctl vdctl and qs ipc, the same changes as the keys: keys pressed with wtype
# reach the focused window, not Hyprland's binds. wtype only types into a terminal or the window switcher.
#
# Environment:
#   VDM_DEMO_LEFT, VDM_DEMO_RIGHT   connectors of the two monitors, left to right (default DP-4, DP-3)
#   VDM_DEMO_OUT                    where the clips go (default build/demo)
#   VDM_DEMO_SHELL                  yk-qshell's shell directory, for qs ipc (default /code/yk-qshell/shell)
#
# The demo's configuration must be on (config.sh on); the script refuses otherwise. It asks before
# starting, and says what to do in the scenes that need a person (7: a cable).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"

scene="${1:?usage: record.sh <scene> [--only]}"
shift
only=0
for a in "$@"; do
  case "$a" in
    --only) only=1 ;;
    *) echo "record.sh: unknown option $a" >&2; exit 2 ;;
  esac
done

left="${VDM_DEMO_LEFT:-DP-4}"
right="${VDM_DEMO_RIGHT:-DP-3}"
out="${VDM_DEMO_OUT:-$root/build/demo}/scene-$scene"
shell_dir="${VDM_DEMO_SHELL:-/code/yk-qshell/shell}"

[[ "$("$here/config.sh" status)" == on ]] || { echo "record.sh: the demo's configuration is not on: dbg/demo/config.sh on" >&2; exit 1; }
for t in wf-recorder ffmpeg gifski hyprctl qs wtype; do
  command -v "$t" > /dev/null || { echo "record.sh: $t is missing" >&2; exit 1; }
done

# ── Actions ────────────────────────────────────────────────────────────────
# The changes the keys of vdm-demo.lua and keybinding.lua make.
pause() { sleep "${1:-1.2}"; }
ipc() { qs ipc -p "$shell_dir" call "$@" > /dev/null; }
vdctl() { hyprctl vdctl "$@" > /dev/null; }

switch_to() { vdctl switch "$1"; }
switch_back() { vdctl switch last; }
move_to() { vdctl move "$1" follow; }
scratchpad() { vdctl scratchpad toggle term; }
sticky() { vdctl sticky toggle; }
type_line() { wtype "$1"; wtype -k Return; }

# window <class> [title part]: the address of the first such window (of fill.sh), or nothing.
window() {
  hyprctl -j clients | python3 -c 'import json,sys
for c in json.load(sys.stdin):
    if c["class"] == sys.argv[1] and sys.argv[2] in c["title"]: print(c["address"]); break' "$1" "${2:-}"
}
focus() { if [[ -n "$1" ]]; then vdctl focus "window=$1"; else echo "  no window to focus" >&2; fi; }
exec_on() {
  hyprctl -j vdctl "$(python3 -c 'import json,sys; print(json.dumps({"op": "exec", "desktop": int(sys.argv[1]), "output": sys.argv[2], "command": sys.argv[3]}))' "$@")" > /dev/null
}
# The scratchpad terminals a scene opened: those in a scratchpad of the plugin's.
close_scratchpads() {
  hyprctl -j clients | python3 -c 'import json,sys
for c in json.load(sys.stdin):
    if c["class"] == "vdm-term" and c["workspace"]["name"].startswith("special:vdm-"): print(c["pid"])' |
    while read -r p; do kill "$p" 2> /dev/null || true; done
}

# cue <n>: n short tones, for a person who cannot read the terminal while it records (the clip has no
# sound). A second of silence first: Bluetooth headphones drop the start of a sound after a pause.
cue() {
  local wav="${XDG_RUNTIME_DIR:-/tmp}/vdm-demo-cue-$1.wav"
  [[ -f "$wav" ]] || ffmpeg -loglevel error -y -f lavfi \
    -i "aevalsrc='if(gte(t,1.2)*lt(mod(t-1.2,0.6),0.35),0.6*sin(2*PI*880*t),0)':s=48000:d=$(awk -v n="$1" 'BEGIN { print 1.2 + 0.6 * n }')" \
    -ac 2 "$wav"
  pw-play "$wav" 2> /dev/null &
}
status() { hyprctl -j vdstatus; }
profile() { status | python3 -c 'import json,sys; p=json.load(sys.stdin)["profile"]; print(p["name"] if p else "")'; }
# wait_lid <yes|no>: until hyprland-vdm counts the lid closed (yes) or open (no), two minutes at most.
wait_lid() {
  local i
  changed_at=0
  for ((i = 0; i < 1200; i++)); do
    [[ "$(lid_closed)" == "$1" ]] && { echo "  lid closed: $1"; changed_at="$(elapsed)"; return; }
    sleep 0.1
  done
  echo "  the lid did not change within two minutes" >&2
}
lid_closed() { status | python3 -c 'import json,sys; l=json.load(sys.stdin)["lid"]; print("yes" if l and l["closed"] else "no")'; }
wait_profile_change() {
  local was now i
  changed_at=0
  was="$(profile)"
  for ((i = 0; i < 1200; i++)); do
    now="$(profile)"
    [[ "$now" != "$was" ]] && { echo "  profile $was → $now"; changed_at="$(elapsed)"; return; }
    sleep 0.1
  done
  echo "  the profile did not change within two minutes" >&2
}

# ── Scenes ─────────────────────────────────────────────────────────────────
# What a person is told before the recording starts, what is set up before it (prepare), what runs while
# it records (act), and what puts things back after it (finish).
monitors=("$left" "$right")
prepare() { switch_to 1; pause; }
finish() { switch_to 1; }
case "$scene" in
  1) before="Desktop 1 shown, windows on desktops 1–5 of both monitors."
     act() { for d in 2 3 4 5 1; do switch_to "$d"; pause 1.4; done; switch_to 4; pause 1.4; switch_back; pause 1.6; } ;;
  2) before="Desktop 1 shown, the focus on a terminal on the left monitor; desktop 3 has windows of its own."
     prepare() { switch_to 1; pause; focus "$(window vdm-demo-main)"; pause; }
     act() { pause; move_to 3; pause 2; switch_to 1; pause 1.6; }
     finish() { vdctl move 1 "window=$(window vdm-demo-main)"; switch_to 1; } ;;
  3) before="Desktop 1 shown, three or more windows on it across both monitors."
     act() {
       ipc desktops overview; pause 3; ipc desktops overview; pause
       ipc desktops windows toggle; pause; wtype -k Tab -s 900 -k Tab -s 900 -k Tab; pause; wtype -k Return; pause 1.5
     } ;;
  4) monitors=("$left")
     before="Windows on desktops 3 (master) and 5 (monocle) of the left monitor."
     act() {
       switch_to 3; pause 2; switch_to 5; pause 2; switch_to 3; pause
       vdctl desktop current set layout=scrolling; pause 2.5; vdctl desktop current reset layout; pause 1.6
     } ;;
  5) monitors=("$left")
     before="Desktop 1 shown, the focus on the left monitor; the scratchpads empty."
     prepare() { switch_to 1; pause; focus "$(window vdm-demo-main)"; pause; }
     finish() { close_scratchpads; switch_to 1; }
     act() {
       scratchpad; pause 1.5; type_line "echo desktop 1"; pause; scratchpad; pause
       switch_to 2; pause; scratchpad; pause 1.5; type_line "echo desktop 2"; pause; scratchpad; pause
       switch_to 1; pause; scratchpad; pause 2; scratchpad; pause
     } ;;
  6) monitors=("$left")
     before="A small floating window (a clock, a player) on desktop 1 of the left monitor, with the focus."
     prepare() { switch_to 1; pause; focus "$(window vdm-demo-clock)"; pause; }
     act() { sticky; pause; for d in 2 3 4 1; do switch_to "$d"; pause 1.4; done; sticky; pause; switch_to 2; pause 1.6; switch_to 1; pause; } ;;
  7) monitors=("$left")   # the right one goes away while it records
     before="Profile desk, windows on both monitors. You unplug the right monitor when you like, then plug it back once its windows are on the left one; the wait before is cut."
     act() {
       echo "  ▶ unplug the right monitor (one tone)"; cue 1; wait_profile_change; trim_from="$(awk -v t="$changed_at" 'BEGIN { t -= 2; print (t < 0 ? 0 : t) }')"
       pause 4; echo "  ▶ plug it back (two tones)"; cue 2; wait_profile_change; pause 5
     }
     finish() { switch_to 1; echo "  ▶ done (three tones)"; cue 3; } ;;
  8) before="Profile desk with the lid open, a terminal on the laptop's panel. You close the lid at one tone: the terminal comes over to the monitors; you open it at two tones: it goes back. The wait before is cut."
     prepare() {
       switch_to 1; pause
       exec_on 1 laptop "kitty --class vdm-demo-lid -o font_size=13 --directory '$root' sh -c 'git log --oneline --graph --color=always -30; exec env PS1=\"$ \" bash --norc --noprofile'"; pause 3
     }
     act() {
       echo "  ▶ close the lid (one tone)"; cue 1; wait_lid yes; trim_from="$(awk -v t="$changed_at" 'BEGIN { t -= 2; print (t < 0 ? 0 : t) }')"
       pause 4; echo "  ▶ open the lid (two tones)"; cue 2; wait_lid no; pause 4
     }
     finish() {
       local a; a="$(window vdm-demo-lid)"
       [[ -z "$a" ]] || kill "$(hyprctl -j clients | python3 -c 'import json,sys; print(next(c["pid"] for c in json.load(sys.stdin) if c["address"] == sys.argv[1]))' "$a")"
       switch_to 1; echo "  ▶ done (three tones)"; cue 3
     } ;;
  *) echo "record.sh: scene $scene is not recorded by this script (1–8)" >&2; exit 2 ;;
esac

echo "Scene $scene, recording ${monitors[*]}."
echo "Before: $before"
read -r -p "Enter to start, Ctrl+C to stop: " _
prepare

# ── Recording ──────────────────────────────────────────────────────────────
# trim_from: seconds cut from the start of the clip, where a scene waits for a person.
trim_from=0
started="$(date +%s.%N)"
elapsed() { awk -v a="$started" -v b="$(date +%s.%N)" 'BEGIN { printf "%.2f", b - a }'; }
mkdir -p "$out"
pids=()
stop() { for p in "${pids[@]}"; do kill -INT "$p" 2> /dev/null || true; done; wait "${pids[@]}" 2> /dev/null || true; }
trap stop EXIT
for m in "${monitors[@]}"; do
  wf-recorder -y -o "$m" -r 30 -f "$out/$m.mkv" > "$out/$m.log" 2>&1 &
  pids+=($!)
done
sleep 1.5
act
sleep 1
stop
trap - EXIT
finish
echo "Recorded in $out."

# ── The clip ───────────────────────────────────────────────────────────────
# Both monitors side by side, trimmed to the same length.
if (( ${#monitors[@]} == 2 )); then
  ffmpeg -loglevel error -y -ss "$trim_from" -i "$out/${monitors[0]}.mkv" -ss "$trim_from" -i "$out/${monitors[1]}.mkv" \
    -filter_complex "[0:v][1:v]hstack=inputs=2:shortest=1,format=yuv420p" -c:v libx264 -crf 18 "$out/scene-$scene.mp4"
else
  ffmpeg -loglevel error -y -ss "$trim_from" -i "$out/${monitors[0]}.mkv" -vf format=yuv420p -c:v libx264 -crf 18 "$out/scene-$scene.mp4"
fi
echo "$out/scene-$scene.mp4"
(( only )) || "$here/make.sh" "$out/scene-$scene.mp4"
