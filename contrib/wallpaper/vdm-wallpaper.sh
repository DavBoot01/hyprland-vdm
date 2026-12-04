#!/usr/bin/env bash
# Example: gives each output the wallpaper of the desktop it shows, with hyprpaper.
#
# hyprland-vdm only says which wallpaper each output should have (vdstatus slots[].wallpaper
# and the vdm.wallpapers event); this script applies it. Outputs without a declared
# wallpaper ("wallpaper": null) are left alone, or get VDM_WALLPAPER_DEFAULT when it is set.
#
# Needs: hyprctl, jq, socat, a running hyprpaper (0.8 or later: no preload needed).
# Start it from the configuration, after hyprpaper:
#   hl.on("hyprland.start", function() hl.exec_cmd("~/.config/hypr/scripts/vdm-wallpaper.sh") end)
set -u

sock="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/hypr/${HYPRLAND_INSTANCE_SIGNATURE:?not inside Hyprland}/.socket2.sock"
default="${VDM_WALLPAPER_DEFAULT:-}"
declare -A shown=() # connector -> the wallpaper set on it by this script

for tool in hyprctl jq socat; do
    command -v "$tool" >/dev/null || { echo "vdm-wallpaper: $tool is missing" >&2; exit 1; }
done

# Sets the wallpapers of a JSON list of {connector, wallpaper}; only those that changed.
apply() {
    local connector wallpaper
    while IFS=$'\t' read -r connector wallpaper; do
        [[ -z "$wallpaper" ]] && wallpaper="$default"
        [[ -z "$wallpaper" || "${shown[$connector]:-}" == "$wallpaper" ]] && continue
        if hyprctl hyprpaper wallpaper "$connector,$wallpaper" >/dev/null; then
            shown[$connector]="$wallpaper"
        else
            # Not recorded: tried again with the next event.
            echo "vdm-wallpaper: could not set $wallpaper on $connector" >&2
        fi
    done < <(jq -r '.[] | [.connector, (.wallpaper // "")] | @tsv' <<<"$1")
}

# hyprpaper may start after this script.
for _ in $(seq 50); do
    hyprctl hyprpaper listactive >/dev/null 2>&1 && break
    sleep 0.2
done

# Listen first, then read the state: an event posted in between is not lost.
exec {events}< <(socat -U - "UNIX-CONNECT:$sock")
apply "$(hyprctl -j vdstatus | jq -c '.slots // [] | map({connector, wallpaper})')"

while IFS= read -r -u "$events" line; do
    [[ "$line" == vdm.wallpapers\>\>* ]] || continue
    apply "$(jq -c '.outputs' <<<"${line#vdm.wallpapers>>}")"
done
