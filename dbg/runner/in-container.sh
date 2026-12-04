#!/usr/bin/env bash
# in-container.sh [smoke flags…]: inside the vdm-smoke image, builds the read-only checkout mounted
# at /src in a copy of its own, runs the unit tests, then the smoke test under a headless mutter.
# The output goes to /out when it is mounted. Run by dbg/runner/run.sh.
set -uo pipefail

out=/out
[ -d "$out" ] && [ -w "$out" ] || out=$(mktemp -d)
work=$(mktemp -d)
cp -a /src/. "$work/" && cd "$work" && rm -rf build

cmake -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo >/dev/null || exit 2
cmake --build build -j"$(nproc)" >"$out/build.log" 2>&1 || { tail -30 "$out/build.log"; exit 2; }
ctest --test-dir build --output-on-failure >"$out/unit.log" 2>&1 || { tail -40 "$out/unit.log"; exit 1; }
grep "tests passed" "$out/unit.log"

name=$(printf '%s' "$*" | tr -d ' -'); name=${name:-plain}
RUNNER_TEMP=$out VDM_KEEP_LOG="$out/vdm-$name.log" dbg/runner/headless.sh dbg/smoke_test.sh "$@" \
    >"$out/smoke-$name.txt" 2>&1
rc=$?
cp dbg/hyprland_nested.log "$out/hyprland-$name.log" 2>/dev/null
grep -E "FAIL|passed" "$out/smoke-$name.txt"
exit $rc
