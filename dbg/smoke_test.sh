#!/usr/bin/env bash
#
# smoke_test.sh — automated end-to-end checks of hyprland-vdm in a nested
# Hyprland instance (dbg/hyprland_test.lua, 3 monitors).
#
# Usage: dbg/smoke_test.sh [-r] [-w] [-p] [-k]
#   -r  overlapping user workspace rules (VDM_TEST_RULES=1)
#   -w  kitty windows on plugin workspaces (VDM_TEST_WINDOWS=1)
#   -p  load the plugin from the config instead of `hyprctl plugin load`
#   -k  keep the nested instance running at the end (for manual inspection)
#
# Never touches the host session: every hyprctl call targets the nested
# instance through HYPRLAND_INSTANCE_SIGNATURE. Exit code = number of failures.

set -u

SCRIPT_DIR=$(dirname "$(realpath "$0")")
PROJECT_DIR=$(dirname "$SCRIPT_DIR")
CONFIG_FILE="$SCRIPT_DIR/hyprland_test.lua"
PLUGIN_SO="$PROJECT_DIR/build/libhyprland-vdm.so"
LOG_FILE="$SCRIPT_DIR/hyprland_nested.log"
SCHEMA_DIR="$PROJECT_DIR/docs/schema"
EVENTS_FILE=$(mktemp -t vdm-events.XXXXXX)
EXTRA_FILE=$(mktemp -t vdm-extra.XXXXXX.lua)
HYPR_RUNTIME="$XDG_RUNTIME_DIR/hypr"

TEST_RULES=0 TEST_WINDOWS=0 AUTOLOAD=0 KEEP=0
while getopts "rwpk" opt; do
    case "$opt" in
        r) TEST_RULES=1 ;;
        w) TEST_WINDOWS=1 ;;
        p) AUTOLOAD=1 ;;
        k) KEEP=1 ;;
        *) sed -n '5,10p' "$0"; exit 2 ;;
    esac
done

# Plugin layout: 5 desktops, workspace id = desktop + monitorIndex * 100,
# monitors indexed by name.
MONITOR_NAMES=(WAYLAND-1 WAYLAND-2 WAYLAND-3)
DESKTOPS=5
STRIDE=100
LOAD_CYCLES=3

FAILURES=0
PASSES=0
HYPR_PID=""
EVENTS_PID=""

# ── output ────────────────────────────────────────────────────────────────────
if [ -t 1 ]; then G=$'\e[32m' R=$'\e[31m' Y=$'\e[33m' B=$'\e[1m' N=$'\e[0m'; else G="" R="" Y="" B="" N=""; fi
section() { printf '\n%s== %s%s\n' "$B" "$1" "$N"; }
pass() { PASSES=$((PASSES + 1)); printf '  %sPASS%s %s\n' "$G" "$N" "$1"; }
fail() { FAILURES=$((FAILURES + 1)); printf '  %sFAIL%s %s\n' "$R" "$N" "$1"; [ $# -gt 1 ] && printf '       %s\n' "${@:2}"; }
info() { printf '  %sINFO%s %s\n' "$Y" "$N" "$1"; }
not() { ! "$@"; }
jqok() { jq -e "$@" >/dev/null 2>&1; }
check() { # check <description> <command...>
    local desc=$1; shift
    if "$@"; then pass "$desc"; else fail "$desc"; fi
}

# ── nested instance ───────────────────────────────────────────────────────────
cleanup() {
    events_stop
    rm -f "$EVENTS_FILE" "$EXTRA_FILE"
    if [ -n "$HYPR_PID" ] && [ "$KEEP" -eq 0 ]; then
        kill "$HYPR_PID" 2>/dev/null
        wait "$HYPR_PID" 2>/dev/null
    fi
}
trap cleanup EXIT

hc() { hyprctl "$@" 2>&1; }
hcj() { hyprctl -j "$@" 2>/dev/null; }
compositor_pid() { pgrep -P "$HYPR_PID" -x Hyprland || echo "$HYPR_PID"; }
alive() { kill -0 "$(compositor_pid)" 2>/dev/null; }

start_nested() {
    [ -f "$PLUGIN_SO" ] || { echo "Plugin not built: $PLUGIN_SO (run 'just build')"; exit 2; }
    local tool
    for tool in jq socat python3; do
        command -v "$tool" >/dev/null || { echo "$tool is required"; exit 2; }
    done

    local before session
    before=$(command ls -1 "$HYPR_RUNTIME" 2>/dev/null)
    (
        export VDM_TEST_RULES=$TEST_RULES VDM_TEST_WINDOWS=$TEST_WINDOWS VDM_TEST_EXTRA=$EXTRA_FILE
        if [ "$AUTOLOAD" -eq 1 ]; then export VDM_PLUGIN="$PLUGIN_SO"; else unset VDM_PLUGIN; fi
        unset HYPRLAND_INSTANCE_SIGNATURE
        exec start-hyprland -- --config "$CONFIG_FILE"
    ) >"$LOG_FILE" 2>&1 &
    HYPR_PID=$!

    unset HYPRLAND_INSTANCE_SIGNATURE
    for _ in $(seq 1 50); do
        sleep 0.2
        for session in $(command ls -1 "$HYPR_RUNTIME" 2>/dev/null); do
            if ! printf '%s\n' "$before" | grep -qxF "$session" && [ -S "$HYPR_RUNTIME/$session/.socket.sock" ]; then
                export HYPRLAND_INSTANCE_SIGNATURE=$session
                break 2
            fi
        done
    done
    [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ] || { echo "Nested instance did not start, see $LOG_FILE"; exit 2; }

    for ((i = 1; i < ${#MONITOR_NAMES[@]}; i++)); do hc output create wayland >/dev/null; done
    wait_for "${#MONITOR_NAMES[@]} monitors" '[ "$(hcj monitors | jq length)" -eq ${#MONITOR_NAMES[@]} ]'
}

# wait_for <description> <shell condition> [timeout s]
wait_for() {
    local deadline=$((SECONDS + ${3:-5}))
    while ! eval "$2"; do
        [ $SECONDS -ge $deadline ] && { info "timeout waiting for $1"; return 1; }
        sleep 0.2
    done
}

# ── socket2 events and JSON schemas ──────────────────────────────────────────
# events_start: record every socket2 line from now on (replaces earlier records).
events_start() {
    events_stop
    : >"$EVENTS_FILE"
    socat -u "UNIX-CONNECT:$HYPR_RUNTIME/$HYPRLAND_INSTANCE_SIGNATURE/.socket2.sock" - \
        >"$EVENTS_FILE" 2>/dev/null &
    EVENTS_PID=$!
    sleep 0.2 # let socat connect before the action under test
}
events_stop() {
    [ -n "$EVENTS_PID" ] || return 0
    kill "$EVENTS_PID" 2>/dev/null
    wait "$EVENTS_PID" 2>/dev/null
    EVENTS_PID=""
}
# expect_event <description> <extended regex on the whole line> [timeout s]
# e.g. expect_event "desktop event" '^vdm\.desktop>>\{.*"desktop":2'
expect_event() {
    if wait_for "$1" "grep -qE '$2' \"\$EVENTS_FILE\"" "${3:-3}"; then pass "$1"; else fail "$1" "no line matching $2"; fi
}
# event_payload <event name>: JSON payload of the last such event (vdm.* events are JSON).
event_payload() { grep -E "^$1>>" "$EVENTS_FILE" | tail -1 | cut -d'>' -f3-; }
# schema_ok <schema name> [<$defs name>] < json: validate against docs/schema/<name>.schema.json
schema_ok() { python3 "$SCRIPT_DIR/schema_check.py" "$SCHEMA_DIR/$1.schema.json" "${@:2}"; }
# vdctl_json <json>: send a vdctl command in its JSON form, print the JSON answer.
vdctl_json() { hyprctl -j vdctl "$1" 2>/dev/null; }

# ── expectations ──────────────────────────────────────────────────────────────
managed_ids() { # all workspace ids the plugin manages
    local m d
    for m in "${!MONITOR_NAMES[@]}"; do
        for ((d = 1; d <= DESKTOPS; d++)); do echo $((d + m * STRIDE)); done
    done
}
expected_monitor() { echo "${MONITOR_NAMES[$((($1 - 1) / STRIDE))]}"; }
plugin_loaded() { hcj plugin list | jq -e 'any(.[]; .name | test("vdm|virtual"; "i"))' >/dev/null; }
ws_json() { hcj workspaces | jq -c --argjson id "$1" '.[] | select(.id == $id)'; }

# A workspace managed by the plugin: exists, persistent, on its monitor.
# With user rules the workspace 3 is contended (user: WAYLAND-2, plugin: WAYLAND-1):
# the outcome is reported, not asserted.
check_managed_workspaces() {
    local id ws monitor expected missing=() wrong=() notpersistent=()
    local all
    all=$(hcj workspaces)
    for id in $(managed_ids); do
        ws=$(jq -c --argjson id "$id" '.[] | select(.id == $id)' <<<"$all")
        if [ -z "$ws" ]; then missing+=("$id"); continue; fi
        monitor=$(jq -r .monitor <<<"$ws")
        expected=$(expected_monitor "$id")
        if [ "$TEST_RULES" -eq 1 ] && [ "$id" -eq 3 ]; then
            info "workspace 3 contended (user rule WAYLAND-2, plugin WAYLAND-1): on $monitor"
        elif [ "$monitor" != "$expected" ]; then
            wrong+=("$id@$monitor(≠$expected)")
        fi
        [ "$(jq -r .ispersistent <<<"$ws")" = true ] || notpersistent+=("$id")
    done
    local n
    n=$(managed_ids | wc -l)
    [ ${#missing[@]} -eq 0 ] && pass "all $n managed workspaces exist" || fail "missing workspaces" "${missing[*]}"
    [ ${#wrong[@]} -eq 0 ] && pass "workspaces on the expected monitor" || fail "workspaces on the wrong monitor" "${wrong[*]}"
    [ ${#notpersistent[@]} -eq 0 ] && pass "all managed workspaces persistent" || fail "non-persistent workspaces" "${notpersistent[*]}"
}

plugin_rule_count() { # enabled persistent rules carrying the plugin's default name ("<name>:<slot>")
    hcj workspacerules | jq '[.[] | select(.enabled != false and .persistent == true
        and ((.defaultName // "") | test(":[0-9]+$")))] | length'
}

check_user_rules_untouched() {
    [ "$TEST_RULES" -eq 1 ] || return 0
    local rules
    rules=$(hcj workspacerules)
    check "user rule r[1-10] intact" jqok 'any(.[]; .workspaceString == "r[1-10]" and .persistent == true and .enabled != false)' <<<"$rules"
    check "user rule 3 → WAYLAND-2 intact" jqok 'any(.[]; .workspaceString == "3" and .monitor == "WAYLAND-2" and (.persistent // false) == false)' <<<"$rules"
    check "user rule 102 default_name intact" jqok 'any(.[]; .workspaceString == "102" and .defaultName == "user-102")' <<<"$rules"
    check "user rule name:mail intact" jqok 'any(.[]; .workspaceString == "name:mail" and .monitor == "WAYLAND-3")' <<<"$rules"
}

check_windows() {
    [ "$TEST_WINDOWS" -eq 1 ] || return 0
    local clients
    clients=$(hcj clients)
    local ws
    for ws in 1 2 102; do
        check "kitty window on workspace $ws" jqok --argjson ws "$ws" 'any(.[]; .workspace.id == $ws)' <<<"$clients"
    done
    check "workspace 102 (with window) on WAYLAND-2" jqok '.monitor == "WAYLAND-2"' <<<"$(ws_json 102)"
    check "special:scratch untouched by the plugin" jqok 'any(.[]; .workspace.name == "special:scratch")' <<<"$clients"
}

check_commands() {
    local out
    check "vdlayout -j returns JSON with $DESKTOPS desktops" \
        jqok --argjson n "$DESKTOPS" '.layout.virtualDesktops | length == $n' <<<"$(hcj vdlayout)"
    check "vdlist -j binds desktop 1 to workspaces 1,101,201" \
        jqok '.layout.virtualDesktops[0].bindings | map(.workspaceId) == [1, 101, 201]' <<<"$(hcj vdlist)"
    out=$(hc vdminfo)
    check "vdminfo answers" test -n "$out" -a "${out#unknown request}" = "$out"
    for m in "${!MONITOR_NAMES[@]}"; do
        out=$(hc printmonitorinfo "$m")
        check "printmonitorinfo $m mentions ${MONITOR_NAMES[$m]}" grep -q "${MONITOR_NAMES[$m]}" <<<"$out"
    done
    # Error paths: must answer with an error, not crash or hang.
    for cmd in "vdinfo abc" "-j vdinfo 99" "printmonitorinfo NOPE" "vdinfo"; do
        # shellcheck disable=SC2086
        out=$(timeout 3 hyprctl $cmd 2>&1 | tr -s '\n ' ' ')
        check "error path '$cmd' answered (${out:0:40})" test -n "$out"
    done
    check "compositor alive after error paths" alive
}

# ── scenario ──────────────────────────────────────────────────────────────────
printf '%sScenario:%s rules=%s windows=%s autoload=%s\n' "$B" "$N" "$TEST_RULES" "$TEST_WINDOWS" "$AUTOLOAD"
start_nested
info "nested instance $HYPRLAND_INSTANCE_SIGNATURE (pid $(compositor_pid))"
[ "$TEST_WINDOWS" -eq 1 ] && wait_for "kitty windows" '[ "$(hcj clients | jq length)" -ge 4 ]' 10

section "load"
if [ "$AUTOLOAD" -eq 1 ]; then
    wait_for "plugin from config" plugin_loaded
else
    events_start
    out=$(hc plugin load "$PLUGIN_SO")
    [ -n "$out" ] && info "plugin load: $out"
fi
check "plugin loaded" plugin_loaded
# Loaded by hand, the plugin sets up its workspaces after the configuration reload it requests.
wait_for "plugin rules" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * ${#MONITOR_NAMES[@]})) ]'
if [ "$AUTOLOAD" -eq 0 ]; then
    # Workspace 205 (desktop 5 on the third monitor) is created by the plugin in every scenario.
    expect_event "socket2 announces workspace 205" '^createworkspacev2>>205,'
    events_stop
fi
check "plugin rules installed ($((DESKTOPS * ${#MONITOR_NAMES[@]})))" \
    test "$(plugin_rule_count)" -eq $((DESKTOPS * ${#MONITOR_NAMES[@]}))
check_managed_workspaces
check_user_rules_untouched
check_windows

section "hyprctl commands"
check_commands

section "lua configuration"
# extra_config <lua code using `vdm`>: becomes part of the plugin section on the next reload.
extra_config() { printf 'local vdm = ...\n%s\n' "$1" >"$EXTRA_FILE"; }
reload_config() { hc reload >/dev/null; sleep 1; }
config_errors() { hcj configerrors | jq -r '.[]'; }

extra_config 'vdm.desktops({ count = 3, names = { "One", "Two", "Three" } })'
reload_config
check "no configuration errors" test -z "$(config_errors)"
check "vdm.desktops count = 3 applied" jqok '.vdeskCount == 3' <<<"$(hcj vdlist)"
check "rules follow the new count (9)" test "$(plugin_rule_count)" -eq 9

extra_config 'vdm.desktops({ count = "four", colour = 1 })'
reload_config
errors=$(config_errors)
check "error overlay names field 'count'" grep -q "hl.plugin.vdm.desktops: field 'count'" <<<"$errors"
check "error overlay names unknown field 'colour'" grep -q "field 'colour': unknown field" <<<"$errors"
check "previous settings kept on errors" jqok '.vdeskCount == 3' <<<"$(hcj vdlist)"
check "compositor alive after the invalid declaration" alive

extra_config 'vdm.desktops({}); vdm.desktops({})'
reload_config
check "second vdm.desktops call reported" grep -q "called more than once" <<<"$(config_errors)"

out=$(hc eval 'hl.plugin.vdm.desktops({ count = 2 })')
check "vdm.desktops refused outside the configuration (${out:0:50})" grep -q "configuration function" <<<"$out"

extra_config ''
reload_config
check "back to the defaults" jqok --argjson n "$DESKTOPS" '.vdeskCount == $n' <<<"$(hcj vdlist)"
check "no configuration errors after the fix" test -z "$(config_errors)"

section "config reload"
hc reload >/dev/null
sleep 1
check "compositor alive after reload" alive
check "plugin still loaded" plugin_loaded
check_managed_workspaces
check_user_rules_untouched
check_windows

section "monitor hot-plug"
hc output create wayland >/dev/null
wait_for "4th monitor" '[ "$(hcj monitors | jq length)" -eq 4 ]'
extra=$(hcj monitors | jq -r '.[].name' | grep -vxF -f <(printf '%s\n' "${MONITOR_NAMES[@]}") | head -1)
info "added $extra"
hc output remove "$extra" >/dev/null
wait_for "back to 3 monitors" '[ "$(hcj monitors | jq length)" -eq 3 ]'
check "compositor alive after hot-plug" alive
check_managed_workspaces

section "unload"
hc plugin unload "$PLUGIN_SO" >/dev/null
sleep 0.5
check "compositor alive after unload" alive
check "plugin unloaded" not plugin_loaded
check "commands unregistered" grep -qi "unknown" <<<"$(hc vdminfo)"
check "plugin rules released" test "$(plugin_rule_count)" -eq 0
check_user_rules_untouched
check "plugin .so unmapped" not grep -qF "$PLUGIN_SO" "/proc/$(compositor_pid)/maps"
survivors=$(hcj workspaces | jq -c '[.[] | select(.id > 0) | .id] | sort')
info "workspaces left: $survivors"
if [ "$TEST_RULES" -eq 0 ] && [ "$TEST_WINDOWS" -eq 0 ]; then
    check "only the visible workspaces survive" test "$(jq length <<<"$survivors")" -eq ${#MONITOR_NAMES[@]}
fi
check_windows

section "load/unload cycles"
for ((c = 1; c <= LOAD_CYCLES; c++)); do
    hc plugin load "$PLUGIN_SO" >/dev/null
    ok=1
    plugin_loaded || ok=0
    wait_for "plugin rules" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * ${#MONITOR_NAMES[@]})) ]' || ok=0
    hc plugin unload "$PLUGIN_SO" >/dev/null
    grep -qF "$PLUGIN_SO" "/proc/$(compositor_pid)/maps" && ok=0
    alive || ok=0
    check "cycle $c: load, rules, unload, unmapped" test $ok -eq 1
done

# ── summary ───────────────────────────────────────────────────────────────────
printf '\n%s%d passed, %d failed%s\n' "$B" "$PASSES" "$FAILURES" "$N"
if [ "$KEEP" -eq 1 ]; then
    echo "Nested instance kept: export HYPRLAND_INSTANCE_SIGNATURE=$HYPRLAND_INSTANCE_SIGNATURE (pid $HYPR_PID)"
fi
exit "$FAILURES"
