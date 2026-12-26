#!/usr/bin/env bash
# Makes the README's forms of a recorded clip: a WebM and a GIF beside it, and says their sizes.
# Usage: make.sh <clip.mp4> [width]   (default width 1280: two monitors side by side, a GIF under 10 MB)
#
# GitHub shows a GIF in a README as an image; a video it plays only when uploaded to an issue or a
# release, up to 10 MB on a free account. Keep the GIF under 10 MB: lower the width, or VDM_DEMO_FPS.
set -euo pipefail
clip="${1:?usage: make.sh <clip.mp4> [width]}"
width="${2:-1280}"
fps="${VDM_DEMO_FPS:-15}"
base="${clip%.*}"

ffmpeg -loglevel error -y -i "$clip" -vf "scale=$width:-2:flags=lanczos" -c:v libvpx-vp9 -crf 34 -b:v 0 -row-mt 1 -an "$base.webm"
gifski --quiet --fps "$fps" --width "$width" --quality 80 -o "$base.gif" "$clip"

for f in "$base.webm" "$base.gif"; do
  size=$(stat -c %s "$f")
  printf '%s  %d KB' "$f" $((size / 1024))
  (( size > 10 * 1024 * 1024 )) && printf '  over 10 MB'
  printf '\n'
done
