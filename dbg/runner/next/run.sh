#!/usr/bin/env bash
# run.sh [ref] [smoke flags…]: the unit and smoke tests of this checkout against another Hyprland,
# built from source in a container: a branch, a tag or a full commit of hyprwm/Hyprland (default
# main). The image is built once per Hyprland commit; the first time takes several minutes.
# Needs podman, a GPU (/dev/dri) and the network.
# Exit status: 0 passed; 1 the plugin does not build or a test fails; 3 Hyprland itself does not build
# (nothing is known about the plugin); 2 anything else.
set -euo pipefail

root=$(cd "$(dirname "$0")/../../.." && pwd)
repo=https://github.com/hyprwm/Hyprland
ref=main
if [ $# -gt 0 ] && [[ $1 != -* ]]; then ref=$1; shift; fi

if [[ $ref =~ ^[0-9a-f]{40}$ ]]; then
    commit=$ref
else
    # An annotated tag's commit is on the line ending with ^{}.
    refs=$(git ls-remote "$repo" "refs/heads/$ref" "refs/tags/$ref" "refs/tags/$ref^{}")
    commit=$(awk '/\^\{\}$/ { peeled = $1 } { last = $1 } END { print peeled ? peeled : last }' <<<"$refs")
    [ -n "$commit" ] || { echo "no branch or tag $ref in $repo (a commit must be given in full)"; exit 2; }
fi
echo "Hyprland $ref: $commit"

out=${VDM_SMOKE_OUT:-$root/build/smoke-next}
mkdir -p "$out"
rm -f "$out/build.log" "$out/unit.log"
image=vdm-next:${commit:0:12}

if ! podman image exists "localhost/$image"; then
    # Hyprland's sources need up to 2 GB per compiler.
    jobs=$(awk '/MemAvailable/ { print int($2 / 2097152) }' /proc/meminfo)
    cores=$(nproc)
    [ "$jobs" -le "$cores" ] || jobs=$cores
    [ "$jobs" -ge 1 ] || jobs=1
    echo "building the image $image (log: $out/image.log)"
    podman build -q -t vdm-smoke "$root/dbg/runner" >/dev/null
    if ! podman build -t "$image" --build-arg HYPRLAND_COMMIT="$commit" --build-arg JOBS="$jobs" \
        "$root/dbg/runner/next" >"$out/image.log" 2>&1; then
        grep -E "error:|CMake Error|Package '.*not found" "$out/image.log" | head -20 || true
        tail -5 "$out/image.log"
        echo "RESULT: Hyprland $ref does not build in the image: the plugin was not tested"
        exit 3
    fi
fi

rc=0
podman run --rm --device /dev/dri --userns=keep-id --security-opt label=disable \
    -v "$root:/src:ro" -v "$out:/out" "localhost/$image" /src/dbg/runner/in-container.sh "$@" || rc=$?
if [ $rc = 0 ]; then
    echo "RESULT: passed with Hyprland $ref (${commit:0:12})"
    exit 0
elif [ ! -s "$out/unit.log" ]; then
    grep -hE "error:" "$out/build.log" 2>/dev/null | sort -u | head -20 || true
    echo "RESULT: the plugin does not build with Hyprland $ref (${commit:0:12}), see $out/build.log"
else
    echo "RESULT: tests fail with Hyprland $ref (${commit:0:12}), see $out"
fi
exit 1
