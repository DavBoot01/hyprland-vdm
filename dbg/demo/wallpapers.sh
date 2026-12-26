#!/usr/bin/env bash
# Makes the demo's wallpapers: one plain gradient per desktop, so that a switch shows at a glance and no
# picture of anyone's is on the screen. Written to ~/.local/share/vdm-demo/wallpapers/<n>.png.
# Usage: wallpapers.sh [WIDTHxHEIGHT]   (default 2560x1440)
set -euo pipefail
size="${1:-2560x1440}"
out="${XDG_DATA_HOME:-$HOME/.local/share}/vdm-demo/wallpapers"
mkdir -p "$out"
# Desktop: from, to. Dark enough for the bar and white text to read over them.
colours=(
  "1 #1d2b53 #3b1d53"
  "2 #103c3c #1d5340"
  "3 #2b2b2b #4a3520"
  "4 #3c1032 #53201d"
  "5 #0f1f33 #10333c"
)
for c in "${colours[@]}"; do
  read -r n from to <<<"$c"
  magick -size "$size" "gradient:$from-$to" -depth 8 "$out/$n.png"
  echo "$out/$n.png"
done
