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

# Bash reads a script while it runs it: an edit during a run breaks it halfway. Run from a copy.
if [ -z "${VDM_SMOKE_ORIGIN:-}" ]; then
    copy=$(mktemp -t vdm-smoke.XXXXXX.sh)
    cp "$0" "$copy"
    VDM_SMOKE_ORIGIN=$(realpath "$0") bash "$copy" "$@"
    rc=$?
    rm -f "$copy"
    exit $rc
fi

SCRIPT_DIR=$(dirname "$VDM_SMOKE_ORIGIN")
PROJECT_DIR=$(dirname "$SCRIPT_DIR")
CONFIG_FILE="$SCRIPT_DIR/hyprland_test.lua"
PLUGIN_SO="$PROJECT_DIR/build/libhyprland-vdm.so"
LOG_FILE="$SCRIPT_DIR/hyprland_nested.log"
SCHEMA_DIR="$PROJECT_DIR/docs/schema"
EVENTS_FILE=$(mktemp -t vdm-events.XXXXXX)
EXTRA_FILE=$(mktemp -t vdm-extra.XXXXXX.lua)
LOG_CAPTURE=$(mktemp -t vdm-log.XXXXXX)
# The nested instance keeps its session apart from the user's (docs/design.md, Sessions).
STATE_DIR=$(mktemp -d -t vdm-state.XXXXXX)
SESSION_FILE="$STATE_DIR/hyprland-vdm/session.json"
HYPR_RUNTIME="$XDG_RUNTIME_DIR/hypr"

TEST_RULES=0 TEST_WINDOWS=0 AUTOLOAD=0 KEEP=0
while getopts "rwpk" opt; do
    case "$opt" in
        r) TEST_RULES=1 ;;
        w) TEST_WINDOWS=1 ;;
        p) AUTOLOAD=1 ;;
        k) KEEP=1 ;;
        *) sed -n '5,10p' "$VDM_SMOKE_ORIGIN"; exit 2 ;;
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
LOG_PID=""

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
    log_stop
    [ -n "${VDM_KEEP_LOG:-}" ] && cp "$LOG_CAPTURE" "$VDM_KEEP_LOG" # the plugin's log, for debugging
    rm -f "$EVENTS_FILE" "$EXTRA_FILE" "$LOG_CAPTURE"
    [ "$KEEP" -eq 0 ] && rm -rf "$STATE_DIR"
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
        export XDG_STATE_HOME=$STATE_DIR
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
# vdm_events: the vdm.* lines recorded since events_start
vdm_events() { grep -E '^vdm\.' "$EVENTS_FILE"; }
# check_events_valid: every recorded vdm.* event validates against events.schema.json
check_events_valid() {
    local line name bad=0
    while IFS= read -r line; do
        name=${line%%>>*}
        schema_ok events "${name#vdm.}" <<<"${line#*>>}" || { bad=$((bad + 1)); info "invalid: $line"; }
    done < <(vdm_events)
    check "$(vdm_events | wc -l) vdm.* events validate against the schema" test "$bad" -eq 0
}
# check_seq_consecutive: seq of the recorded events grows by one
check_seq_consecutive() {
    local seqs
    seqs=$(vdm_events | sed 's/^[^>]*>>//' | jq -s -c 'map(.seq)')
    check "seq consecutive $seqs" jqok 'length > 0 and . == [range(.[0]; .[0] + length)]' <<<"$seqs"
}
# schema_ok <schema name> [<$defs name>] < json: validate against docs/schema/<name>.schema.json
schema_ok() { python3 "$SCRIPT_DIR/schema_check.py" "$SCHEMA_DIR/$1.schema.json" "${@:2}"; }
# vdctl_json <json>: send a vdctl command in its JSON form, print the JSON answer.
vdctl_json() { hyprctl -j vdctl "$1" 2>/dev/null; }

# ── plugin helpers ─────────────────────────────────────────────────────────────
vdm() { hc eval "hl.plugin.vdm.$1" | tr -s '\n' ' '; } # vdm '<call>': run a plugin Lua function
shown() { hcj monitors | jq -r '[sort_by(.name)[] | .activeWorkspace.id] | join(",")'; }
focused_monitor() { hcj monitors | jq -r '.[] | select(.focused) | .name'; }
mon_json() { hcj monitors | jq -c --arg m "$1" '.[] | select(.name == $m)'; }
win_json() { hcj clients | jq -c --arg a "$1" '.[] | select(.address == $a)'; }
win_ws() { win_json "$1" | jq -r .workspace.id; }
expect_win_ws() { # expect_win_ws <description> <address> <workspace>
    wait_for "$1" "[ \"\$(win_ws $2)\" = '$3' ]" 2
    check "$1 → workspace $3 ($(win_ws "$2"))" test "$(win_ws "$2")" = "$3"
}
cursor() { hc cursorpos; }
expect_shown() { # expect_shown <description> <ids in monitor-name order>
    local now
    wait_for "$1" "[ \"\$(shown)\" = '$2' ]" 2
    now=$(shown)
    check "$1 → $2 ($now)" test "$now" = "$2"
}


# expect_vdm_event <description> <topic> <jq condition on the payload>
expect_vdm_event() {
    local cond="grep '^vdm\\.$2>>' \"\$EVENTS_FILE\" | sed 's/^[^>]*>>//' | jq -e -s 'any(.[]; $3)' >/dev/null"
    if wait_for "$1" "$cond" 3; then pass "$1"; else fail "$1" "no vdm.$2 with $3"; fi
}
# extra_config <lua code using `vdm`>: becomes part of the plugin section on the next reload.
extra_config() { printf 'local vdm = ...\n%s\n' "$1" >"$EXTRA_FILE"; }
reload_config() { hc reload >/dev/null; sleep 1; }
config_errors() { hcj configerrors | jq -r '.[]'; }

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
# the plugin's rule wins.
check_managed_workspaces() {
    local id ws monitor expected missing=() wrong=() notpersistent=()
    local all
    all=$(hcj workspaces)
    for id in $(managed_ids); do
        ws=$(jq -c --argjson id "$id" '.[] | select(.id == $id)' <<<"$all")
        if [ -z "$ws" ]; then missing+=("$id"); continue; fi
        monitor=$(jq -r .monitor <<<"$ws")
        expected=$(expected_monitor "$id")
        if [ "$monitor" != "$expected" ]; then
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

# The plugin logs through Hyprland ("[vdm] …"). hyprland.log is written with a delay, so
# log_mark follows the in-memory rolling log from now on; log_since_mark gives the plugin
# lines that arrived after the mark.
LOG_MARK=0
log_mark() {
    log_stop
    : >"$LOG_CAPTURE"
    stdbuf -oL hyprctl rollinglog -f >"$LOG_CAPTURE" 2>/dev/null & # line-buffered: hyprctl holds file output
    LOG_PID=$!
    sleep 0.3 # skip the backlog that rollinglog prints first
    LOG_MARK=$(wc -l <"$LOG_CAPTURE")
}
# monitor_rules_settle: waits until Hyprland stops applying monitor rules (a profile's modesets can
# follow the change that caused them by a moment), so that a log_mark after it starts clean.
monitor_rules_settle() {
    local before now tries=0
    before=$(hyprctl rollinglog 2>/dev/null | grep -c 'Applying monitor rule for')
    while [ $tries -lt 20 ]; do
        sleep 0.5
        now=$(hyprctl rollinglog 2>/dev/null | grep -c 'Applying monitor rule for')
        [ "$now" = "$before" ] && return 0
        before=$now tries=$((tries + 1))
    done
}
log_stop() {
    [ -n "$LOG_PID" ] || return 0
    kill "$LOG_PID" 2>/dev/null
    wait "$LOG_PID" 2>/dev/null
    LOG_PID=""
}
log_since_mark() { tail -n "+$((LOG_MARK + 1))" "$LOG_CAPTURE" | grep -F '[vdm] '; }
lua_prints_since_mark() { tail -n "+$((LOG_MARK + 1))" "$LOG_CAPTURE" | grep -F '[hlPrint] [Lua] '; }
rule_conflict_warnings() { log_since_mark | grep -c "Workspace rule '$1' targets a workspace managed"; }

check_rule_conflicts() { # one warning per conflicting rule since the mark, none for selectors
    [ "$TEST_RULES" -eq 1 ] || return 0
    local n
    for rule in 3 102; do
        wait_for "warning on rule $rule" "[ \$(rule_conflict_warnings $rule) -ge 1 ]" 3
        n=$(rule_conflict_warnings "$rule")
        check "conflict on user rule '$rule' reported once ($n)" test "$n" -eq 1
    done
    n=$(log_since_mark | grep -cE "Workspace rule '(r\[1-10\]|name:mail)'")
    check "selector rules not reported as conflicts" test "$n" -eq 0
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
    local out cmd
    check "vdstatus -j lists $DESKTOPS desktops" \
        jqok --argjson n "$DESKTOPS" '.desktops | length == $n' <<<"$(hcj vdstatus)"
    check "desktop 1 is workspaces 1,101,201" \
        jqok '[.slots[] | .lane * 100 + 1] == [1, 101, 201]' <<<"$(hcj vdstatus)"
    # Removed in v0.4: the old commands are unknown requests.
    for cmd in vdlist vdlayout vdinfo vdminfo printmonitorinfo; do
        out=$(hc $cmd)
        check "$cmd removed" grep -qi "unknown" <<<"$out"
    done
    # Error paths: must answer with an error, not crash or hang.
    for cmd in "vdwindows abc" "-j vdwindows 99" "vdprofile nope" "vdctl"; do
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
log_mark
if [ "$AUTOLOAD" -eq 1 ]; then
    wait_for "plugin from config" plugin_loaded
else
    # Adoption: the first slot (WAYLAND-1) shows workspace 4 before the plugin exists.
    hc dispatch 'hl.dsp.focus({ monitor = "WAYLAND-1" })' >/dev/null
    hc dispatch 'hl.dsp.focus({ workspace = "4", on_current_monitor = true })' >/dev/null
    wait_for "WAYLAND-1 on workspace 4" '[ "$(hcj monitors | jq ".[] | select(.name == \"WAYLAND-1\") | .activeWorkspace.id")" = 4 ]' 5
    events_start
    out=$(hc plugin load "$PLUGIN_SO")
    [ -n "$out" ] && info "plugin load: $out"
fi
check "plugin loaded" plugin_loaded
# The plugin sets up its workspaces on the configuration reload Hyprland runs after a load.
wait_for "plugin rules" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * ${#MONITOR_NAMES[@]})) ]'
if [ "$AUTOLOAD" -eq 0 ]; then
    # Workspace 205 (desktop 5 on the third monitor) is created by the plugin in every scenario.
    expect_event "socket2 announces workspace 205" '^createworkspacev2>>205,'
    expect_event "vdm.ready after the load, seq 1" '^vdm\.ready>>\{.*"seq":1[,}]'
    events_stop
fi
check "plugin rules installed ($((DESKTOPS * ${#MONITOR_NAMES[@]})))" \
    test "$(plugin_rule_count)" -eq $((DESKTOPS * ${#MONITOR_NAMES[@]}))
check_managed_workspaces
check_user_rules_untouched
check_rule_conflicts
check_windows
if [ "$AUTOLOAD" -eq 0 ]; then
    active=$(hcj vdstatus | jq '.groups[] | select(.name == "main") | .active')
    check "adopted desktop 4 from the first slot ($active)" test "$active" = 4
    [ "$active" = 4 ] || info "$(log_since_mark | grep -E 'adopt|sync:|switch|native' | head -12)"
fi

section "hyprctl commands"
check_commands

section "vdctl"
# vdctl_answer <args…>: JSON answer, checked against docs/schema/response.schema.json
answer_ok() { schema_ok response <<<"$1"; }
code_of() { jq -r '.code // "ok"' <<<"$1"; }
ws_name() { hcj workspaces | jq -r --argjson id "$1" '.[] | select(.id == $id) | .name'; }

out=$(hc vdctl switch 2)
check "word form answers ok ($out)" test "$out" = ok
expect_shown "vdctl switch 2" "2,102,202"
out=$(hcj vdctl switch 3 output=WAYLAND-2)
check "JSON answer validates: $out" answer_ok "$out"
check "JSON answer is ok with seq" jqok '.ok == true and (.seq | type == "number")' <<<"$out"
expect_shown "vdctl switch 3 output=WAYLAND-2" "3,103,203"
out=$(vdctl_json '{"op":"switch","desktop":"next","group":"main"}')
check "JSON form: $out" jqok '.ok == true' <<<"$out"
expect_shown "vdctl JSON switch next" "4,104,204"

for case in 'switch 9|not_found' 'switch 1 output=NOPE-1|not_found' 'move 2 window=0x1|not_found' \
    'move 2 window=zz|bad_argument' 'jump 2|bad_argument' 'switch 1 group=a output=b|bad_argument' \
    'profile auto|ok' 'profile nope|not_found' 'swap window=0x1 with=0x2|not_found' \
    '{"op":"move","desktop":"2"}|bad_argument' '{"op":"focus","window":"0x1"}|not_found'; do
    # shellcheck disable=SC2086
    out=$(hcj vdctl ${case%%|*})
    check "vdctl ${case%%|*} → ${case#*|} ($(code_of "$out"))" test "$(code_of "$out")" = "${case#*|}"
    check "  error answer validates" answer_ok "$out"
done
out=$(hc vdctl switch 9)
check "text error ($out)" grep -q '^error: no desktop 9' <<<"$out"
expect_shown "failed commands change nothing" "4,104,204"

# every operation of vdctl.schema.json is accepted (it may still fail on missing targets)
for request in '{"op":"switch","desktop":1,"output":"WAYLAND-1"}' '{"op":"move","desktop":1,"window":"0x1","slot":0,"x":1,"y":2,"follow":true}' \
    '{"op":"rename","desktop":3,"name":"Three"}' '{"op":"profile","name":"auto"}' '{"op":"focus","window":"0x1"}' \
    '{"op":"swap","window":"0x1","with":"0x2"}'; do
    schema_ok vdctl <<<"$request" || fail "request not valid for the schema: $request"
    out=$(vdctl_json "$request")
    check "accepted: $request ($(code_of "$out"))" test "$(code_of "$out")" != bad_argument
done

out=$(hc vdctl rename 2 Web and mail)
check "rename answers ok" test "$out" = ok
check "workspaces renamed on every lane ($(ws_name 2), $(ws_name 102))" \
    test "$(ws_name 2)|$(ws_name 102)|$(ws_name 202)" = "Web and mail:0|Web and mail:1|Web and mail:2"
out=$(hcj vdctl rename 4 Web and mail)
check "duplicate name refused ($(code_of "$out"))" test "$(code_of "$out")" = bad_argument
out=$(vdm 'rename(5, "Five")')
check "vdm.rename from Lua ($(ws_name 5))" test "$(ws_name 5)" = "Five:0"
vdctl_json '{"op":"switch","desktop":1}' >/dev/null

section "queries"
status=$(hcj vdstatus)
check "vdstatus validates against the schema" schema_ok vdstatus <<<"$status"
check "vdstatus: count 5, stride 100, max_slots 4, api 1" \
    jqok '.api == 1 and .count == 5 and .stride == 100 and .max_slots == 4' <<<"$status"
check "vdstatus: slots in connector order with lanes 0-2" \
    jqok '[.slots[] | "\(.slot):\(.connector):\(.lane)"] == ["0:WAYLAND-1:0","1:WAYLAND-2:1","2:WAYLAND-3:2"]' <<<"$status"
check "vdstatus: group main on the shown desktop" jqok '[.groups[] | {name, active, slots}] == [{"name":"main","active":1,"slots":[0,1,2]}]' <<<"$status"
check "vdstatus: logical geometry (WAYLAND-3 at scale 1.5 → 1280x720)" \
    jqok '.slots[2].geometry | .w == 1280 and .h == 720 and .scale == 1.5 and .x == 3200' <<<"$status"
check "vdstatus: reserved range of every slot lane" \
    jqok '.reserved == [{"lane":0,"from":1,"to":5},{"lane":1,"from":101,"to":105},{"lane":2,"from":201,"to":205},{"lane":3,"from":301,"to":305}]' <<<"$status"
check "vdstatus text" grep -q '^desktops: 5 (stride 100' <<<"$(hc vdstatus)"

wins=$(hcj vdwindows)
check "vdwindows validates against the schema" schema_ok vdwindows <<<"$wins"
check "vdwindows lists every desktop on every slot" jqok '[.desktops[] | .slots | length] == [3,3,3,3,3]' <<<"$wins"
check "vdwindows 2 lists desktop 2 only" jqok '[.desktops[].index] == [2]' <<<"$(hcj vdwindows 2)"
check "vdwindows 9 → not_found" jqok '.code == "not_found"' <<<"$(hcj vdwindows 9)"
check "vdwindows abc → bad_argument" jqok '.code == "bad_argument"' <<<"$(hcj vdwindows abc)"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    # Every listed window matches hyprctl clients, converted to output coordinates.
    mismatches=$(jq -n --argjson w "$wins" --argjson c "$(hcj clients)" --argjson m "$(hcj monitors)" '
        [$w.desktops[].slots[] as $s | $s.windows[] as $win
         | ($c[] | select(.address == $win.address)) as $cl
         | ($m[] | select(.name == $s.connector)) as $mon
         | select($cl.at != [$win.x + $mon.x, $win.y + $mon.y] or $cl.size != [$win.w, $win.h]
                  or $cl.workspace.id != $s.workspace)
         | $win.address] | length')
    count=$(jq '[.desktops[].slots[].windows[]] | length' <<<"$wins")
    check "vdwindows geometry matches hyprctl clients ($count windows, $mismatches mismatches)" \
        test "$mismatches" -eq 0 -a "$count" -eq 3
fi
check "vdm.status() from Lua" test "$(vdm 'status()')" = "ok "
check "vdm.windows(2) from Lua" test "$(vdm 'windows(2)')" = "ok "
check "vdm.windows(9) fails" grep -q "no desktop 9" <<<"$(vdm 'windows(9)')"

section "events"
vdctl_json '{"op":"switch","desktop":1}' >/dev/null
log_mark
extra_config 'hl.on("vdm.desktop.changed", function(group, desktop) print("vdm-lua-event " .. group .. " " .. desktop) end)'
reload_config
events_start
seq_before=$(hcj vdstatus | jq .seq)
hc vdctl switch 2 >/dev/null
hc vdctl switch 2 >/dev/null # no change: no event
hc vdctl rename 3 Third >/dev/null
hc dispatch 'hl.dsp.focus({ workspace = "104" })' >/dev/null
expect_vdm_event "vdm.desktop for the switch" desktop '.desktop == 2 and .previous == 1 and .group == "main" and .cause == "plugin"'
expect_vdm_event "vdm.desktops for the rename" desktops 'any(.desktops[]; .index == 3 and .name == "Third")'
expect_vdm_event "vdm.desktop with cause external for a native change" desktop '.desktop == 4 and .cause == "external"'
if [ "$TEST_WINDOWS" -eq 1 ]; then
    W3=$(hcj clients | jq -r '[.[] | select(.workspace.id == 102)][0].address')
    vdm "move_window(5, { window = \"$W3\" })" >/dev/null
    expect_vdm_event "vdm.windows for a moved window" windows '(.workspaces | index(102)) and (.workspaces | index(105))'
    vdm "move_window(2, { window = \"$W3\" })" >/dev/null
    expect_win_ws "window back home" "$W3" 102
fi
sleep 0.2
events_stop
check "one vdm.desktop per change ($(vdm_events | grep -c '^vdm.desktop>>'))" test "$(vdm_events | grep -c '^vdm.desktop>>')" -eq 2
check_events_valid
check_seq_consecutive
first=$(vdm_events | head -1 | sed 's/^[^>]*>>//' | jq .seq)
check "first event follows the snapshot (seq $seq_before → $first)" test "$first" -eq $((seq_before + 1))
answer=$(vdctl_json '{"op":"switch","desktop":1}')
check "vdctl answers the seq of its event ($answer)" jqok --argjson s "$(hcj vdstatus | jq .seq)" '.seq == $s' <<<"$answer"
wait_for "Lua event" "lua_prints_since_mark | grep -q 'vdm-lua-event main 2'"
check "Lua event vdm.desktop.changed(group, desktop) received after a reload" \
    grep -q 'vdm-lua-event main 2' <<<"$(lua_prints_since_mark)"
extra_config ''
reload_config
vdm 'switch(1)' >/dev/null

section "lua configuration"

vdm 'switch(5)' >/dev/null
log_mark
extra_config 'vdm.desktops({ count = 3, names = { "One", "Two", "Three" } })'
reload_config
wait_for "count warning" "log_since_mark | grep -q 'Desktops 4-5 removed'"
check "removed desktops reported: $(log_since_mark | grep -o 'workspaces [0-9, ]* are' | head -1)" \
    grep -q 'workspaces 4, 5, 104, 105, 204, 205 are no longer kept' <<<"$(log_since_mark)"
expect_shown "group on a removed desktop moves to the last one" "3,103,203"
# With -r the user rule r[1-10] keeps 4 and 5 persistent: only the plugin's own go.
removed_left() {
    hcj workspaces | jq --argjson rules "$TEST_RULES" '[.[] | select(.id != null)
        | select(.id % 100 == 4 or .id % 100 == 5) | select($rules == 0 or .id > 10)] | length'
}
wait_for "removed workspaces destroyed" '[ "$(removed_left)" -eq 0 ]'
check "workspaces of removed desktops destroyed ($(removed_left) left)" test "$(removed_left)" -eq 0
check "no configuration errors" test -z "$(config_errors)"
check "vdm.desktops count = 3 applied" jqok '.count == 3' <<<"$(hcj vdstatus)"
check "rules follow the new count (9)" test "$(plugin_rule_count)" -eq 9

extra_config 'vdm.desktops({ count = "four", colour = 1 })'
reload_config
errors=$(config_errors)
check "error overlay names field 'count'" grep -q "hl.plugin.vdm.desktops: field 'count'" <<<"$errors"
check "error overlay names unknown field 'colour'" grep -q "field 'colour': unknown field" <<<"$errors"
check "previous settings kept on errors" jqok '.count == 3' <<<"$(hcj vdstatus)"
check "compositor alive after the invalid declaration" alive

extra_config 'vdm.output("left", { connector = "WAYLAND-1" })
vdm.output("left", { model = "X" })
vdm.profile("p", { outputs = { { output = "left" }, { output = "nope" } } })
vdm.output("tv", { model = "TV", binding = "output", lane = 2 })'
reload_config
errors=$(config_errors)
check "duplicate output reported" grep -q 'vdm.output("left"): an output named' <<<"$errors"
check "undeclared output in a profile reported" grep -q "vdm.profile(\"p\"): output 'nope' is not declared" <<<"$errors"
check "lane inside the slot lanes reported" grep -q 'reserved for slots' <<<"$errors"
extra_config 'vdm.output("left", { connector = "WAYLAND-1" }); vdm.output("right", { connector = "WAYLAND-2" })
vdm.profile("pair", { outputs = { { output = "left", position = "0x0" }, { output = "right" } } })'
reload_config
check "valid outputs and profiles give no errors" test -z "$(config_errors)"

extra_config 'vdm.desktops({}); vdm.desktops({})'
reload_config
check "second vdm.desktops call reported" grep -q "called more than once" <<<"$(config_errors)"

out=$(hc eval 'hl.plugin.vdm.desktops({ count = 2 })')
check "vdm.desktops refused outside the configuration (${out:0:50})" grep -q "configuration function" <<<"$out"

extra_config 'vdm.desktops({ count = 4, stride = 10 })
hl.workspace_rule({ workspace = tostring(vdm.workspace(3, 1)), default_name = "from-vdm-workspace" })'
reload_config
check "vdm.workspace(3, 1) in the configuration uses the declared stride (13)" \
    jqok 'any(.[]; .workspaceString == "13" and .defaultName == "from-vdm-workspace")' <<<"$(hcj workspacerules)"
for call in 'workspace(9, 0)|no desktop 9' 'workspace(1, 7)|outside 0..3' 'workspace(1, "DP-1")|no output named'; do
    out=$(vdm "${call%%|*}")
    check "vdm.${call%%|*} fails (${out:0:60})" grep -q "${call#*|}" <<<"$out"
done
check "vdm.workspace at runtime" test "$(vdm 'workspace(2, 2)')" = "ok "
extra_config ''
reload_config
check "back to the defaults" jqok --argjson n "$DESKTOPS" '.count == $n' <<<"$(hcj vdstatus)"
check "no configuration errors after the fix" test -z "$(config_errors)"

section "variable number of desktops"
extra_config 'vdm.desktops({ min = 2, max = 6 })'
reload_config
check "no configuration errors with min and max" test -z "$(config_errors)"
check "min/max reported, the number kept on reload" \
    jqok --argjson n "$DESKTOPS" '.count == $n and .min == 2 and .max == 6 and .dynamic == null' <<<"$(hcj vdstatus)"
check "vdm.workspace accepts a desktop up to max (6)" test "$(vdm 'workspace(6, 0)')" = "ok "
out=$(vdm 'workspace(7, 0)')
check "vdm.workspace refuses beyond max (${out:0:40})" grep -q 'at most 6' <<<"$out"
extra_config 'vdm.desktops({ min = 2, max = 3 })'
reload_config
check "a lower max clamps the number" jqok '.count == 3 and .max == 3' <<<"$(hcj vdstatus)"
check "rules follow the clamped number (9)" test "$(plugin_rule_count)" -eq 9
extra_config 'vdm.desktops({ count = 4, min = 2 })
vdm.desktops({ max = 9, dynamic = { spare = 0 } })'
reload_config
errors=$(config_errors)
check "count with min reported" grep -q "field 'count': cannot be combined" <<<"$errors"
extra_config 'vdm.desktops({ dynamic = {} })'
reload_config
check "dynamic without max reported" grep -q "field 'max': required with dynamic" <<<"$(config_errors)"
extra_config ''
reload_config
check "back to a fixed number" jqok --argjson n "$DESKTOPS" '.count == $n and .min == $n and .max == $n' <<<"$(hcj vdstatus)"

section "switching"
vdm 'switch(1)' >/dev/null
focus_before=$(focused_monitor)
cursor_before=$(cursor)
vdm 'switch(2)' >/dev/null
expect_shown "switch(2) shows desktop 2 everywhere" "2,102,202"
check "focus stays on $focus_before" test "$(focused_monitor)" = "$focus_before"
check "cursor does not move ($cursor_before)" test "$(cursor)" = "$cursor_before"
vdm 'switch(3, { output = "WAYLAND-2" })' >/dev/null
expect_shown "switch(3, output = WAYLAND-2) switches group main" "3,103,203"
check "focus still on $focus_before" test "$(focused_monitor)" = "$focus_before"
vdm 'switch("next")' >/dev/null
expect_shown "next" "4,104,204"
vdm 'switch(5)' >/dev/null
vdm 'switch("next")' >/dev/null
expect_shown "next from the last desktop wraps" "1,101,201"
vdm 'switch("prev")' >/dev/null
expect_shown "prev from the first desktop wraps" "5,105,205"
out=$(vdm 'switch(5)')
check "switching to the active desktop answers ok (${out:0:30})" test -z "${out#ok }"
for call in 'switch(9)|no desktop 9' 'switch(1, { output = "NOPE-1" })|no output named' \
    'switch(1, { group = "side" })|no group named' 'switch("up")|target must be' \
    'switch(1, { group = "main", output = "WAYLAND-1" })|not both' 'switch(1, { colour = 1 })|unknown option'; do
    out=$(vdm "${call%%|*}")
    check "${call%%|*} fails (${out:0:60})" grep -q "${call#*|}" <<<"$out"
done
expect_shown "failed switches change nothing" "5,105,205"
vdm 'switch(1)' >/dev/null
expect_shown "back to desktop 1" "1,101,201"

# The previous desktop: switch("last") and back_and_forth.
vdm 'switch(4)' >/dev/null
check "vdstatus reports the previous desktop" jqok '.groups[0].previous == 1' <<<"$(hcj vdstatus)"
check "vdstatus with previous validates" schema_ok vdstatus <<<"$(hcj vdstatus)"
vdm 'switch("last")' >/dev/null
expect_shown "switch(\"last\") goes back to desktop 1" "1,101,201"
out=$(hcj vdctl switch last)
check "vdctl switch last answers ok ($out)" answer_ok "$out"
expect_shown "and forth to desktop 4" "4,104,204"
vdctl_json '{"op":"switch","desktop":"last"}' >/dev/null
expect_shown "JSON desktop \"last\"" "1,101,201"
vdm 'switch(1)' >/dev/null
expect_shown "back_and_forth off: switching to the shown desktop stays" "1,101,201"
extra_config 'vdm.desktops({ back_and_forth = true })'
reload_config
vdm 'switch(3)' >/dev/null
vdm 'switch(3)' >/dev/null
expect_shown "back_and_forth: switch(3) twice goes back to desktop 1" "1,101,201"
hc vdctl switch 1 >/dev/null
expect_shown "back_and_forth with vdctl: forth to desktop 3" "3,103,203"
extra_config ''
reload_config
vdm 'switch(1)' >/dev/null
expect_shown "desktop 1 again" "1,101,201"

if [ "$TEST_WINDOWS" -eq 1 ]; then
    # A fullscreen window keeps its state when its workspace comes back.
    addr=$(hcj clients | jq -r '[.[] | select(.workspace.id == 1)][0].address')
    hc dispatch "hl.dsp.window.fullscreen({ action = \"set\", window = \"address:$addr\" })" >/dev/null
    wait_for "fullscreen" "hcj clients | jq -e --arg a $addr '.[] | select(.address == \$a) | .fullscreen != 0' >/dev/null"
    vdm 'switch(2)' >/dev/null
    vdm 'switch(1)' >/dev/null
    check "fullscreen window still fullscreen after switching away and back" \
        jqok --arg a "$addr" '.[] | select(.address == $a) | .fullscreen != 0' <<<"$(hcj clients)"
    hc dispatch "hl.dsp.window.fullscreen({ action = \"unset\", window = \"address:$addr\" })" >/dev/null

    # An open scratchpad stays open above the new workspace.
    mon=$(focused_monitor)
    hc dispatch 'hl.dsp.workspace.toggle_special("scratch")' >/dev/null
    special_on() { hcj monitors | jq -r --arg m "$mon" '.[] | select(.name == $m) | .specialWorkspace.name'; }
    wait_for "scratchpad open" '[ "$(special_on)" = "special:scratch" ]'
    vdm 'switch(3)' >/dev/null
    check "scratchpad still open on $mon after switching ($(special_on))" test "$(special_on)" = "special:scratch"
    hc dispatch 'hl.dsp.workspace.toggle_special("scratch")' >/dev/null
    vdm 'switch(1)' >/dev/null
fi

section "native workspace changes"
vdm 'switch(1)' >/dev/null
hc dispatch 'hl.dsp.focus({ workspace = "103" })' >/dev/null
expect_shown "native focus on workspace 103: the group follows" "3,103,203"
hc dispatch 'hl.dsp.focus({ workspace = "5" })' >/dev/null
expect_shown "native focus on workspace 5: the group follows" "5,105,205"
vdm 'switch(1)' >/dev/null
expect_shown "plugin switch after native changes" "1,101,201"

extra_config 'vdm.desktops({ sync_external = false })'
reload_config
hc dispatch 'hl.dsp.focus({ workspace = "104" })' >/dev/null
sleep 0.5
check "sync_external = false: only WAYLAND-2 changes ($(shown))" test "$(shown)" = "1,104,201"
vdm 'switch(1)' >/dev/null
expect_shown "the next switch restores the group" "1,101,201"
extra_config ''
reload_config

section "window operations"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    # The window on 102 is neither maximized nor fullscreen (Hyprland refuses to move those).
    W=$(hcj clients | jq -r '[.[] | select(.workspace.id == 102)][0].address')
    info "test window $W (workspace 102)"

    vdm "move_window(3, { window = \"$W\" })" >/dev/null
    expect_win_ws "move by address stays on its slot" "$W" 103
    vdm "move_window(2, { window = \"${W#0x}\", output = \"WAYLAND-2\" })" >/dev/null
    expect_win_ws "move to an output (address without 0x)" "$W" 102
    vdm "move_window(4, { window = \"$W\", slot = 2 })" >/dev/null
    expect_win_ws "move to a slot" "$W" 204
    vdm 'switch(1)' >/dev/null
    vdm "move_window(5, { window = \"$W\", slot = 1, follow = true })" >/dev/null
    expect_win_ws "move with follow" "$W" 105
    expect_shown "follow switches the destination group" "5,105,205"
    vdm 'switch(1)' >/dev/null

    # Floating: relative position kept across outputs of different size, or x/y.
    # Made floating while shown: dispatchers ignore windows on hidden workspaces.
    vdm "move_window(1, { window = \"$W\", slot = 0 })" >/dev/null
    expect_win_ws "back on a shown workspace" "$W" 1
    for mode in maximized fullscreen; do # Hyprland refuses to move or resize those
        hc dispatch "hl.dsp.window.fullscreen({ action = \"unset\", mode = \"$mode\", window = \"address:$W\" })" >/dev/null
    done
    hc dispatch "hl.dsp.window.float({ action = \"set\", window = \"address:$W\" })" >/dev/null
    hc dispatch "hl.dsp.window.resize({ x = 400, y = 300, window = \"address:$W\" })" >/dev/null
    wait_for "400x300 floating window" "win_json $W | jq -e '.floating and .size == [400,300]' >/dev/null"
    vdm "move_window(1, { window = \"$W\", slot = 0, x = 192, y = 108 })" >/dev/null
    expect_win_ws "floating move with x/y" "$W" 1
    wait_for "floating window at 192,108" "[ \"\$(win_json $W | jq -c .at)\" = '[192,108]' ]" 2
    at=$(win_json "$W" | jq -c .at)
    check "floating window at x/y relative to WAYLAND-1 ($at)" test "$at" = "[192,108]"
    m1=$(mon_json WAYLAND-1) m2=$(mon_json WAYLAND-2)
    vdm "move_window(1, { window = \"$W\", slot = 1 })" >/dev/null
    expect_win_ws "floating move to another output" "$W" 101
    relpos() { jq -n --argjson w "$(win_json "$W")" --argjson m "$m2" \
        '[(($w.at[0] - $m.x) / $m.width * 100 | round), (($w.at[1] - $m.y) / $m.height * 100 | round)]' | tr -d ' \n'; }
    wait_for "relative position" '[ "$(relpos)" = "[10,10]" ]' 2
    rel=$(jq -n --argjson w "$(win_json "$W")" --argjson m "$m2" \
        '[(($w.at[0] - $m.x) / $m.width * 100 | round), (($w.at[1] - $m.y) / $m.height * 100 | round)]' | tr -d ' \n')
    check "floating window keeps its relative position, 10%/10% ($rel)" test "$rel" = "[10,10]"
    hc dispatch "hl.dsp.window.float({ action = \"unset\", window = \"address:$W\" })" >/dev/null

    # Focus a window on a hidden desktop: its group switches, then it gets focus.
    vdm "move_window(3, { window = \"$W\", slot = 1 })" >/dev/null
    expect_win_ws "window parked on desktop 3" "$W" 103
    vdm 'switch(1)' >/dev/null
    vdm "focus_window(\"$W\")" >/dev/null
    expect_shown "focus_window shows the window's desktop" "3,103,203"
    check "focus_window gives the window focus" jqok --arg a "$W" '.address == $a' <<<"$(hcj activewindow)"

    for call in "move_window(2, { window = \"0x1\" })|no window 0x1" "move_window(2, { window = \"zz\" })|not a window address" \
        "move_window(2, { window = \"$W\", output = \"NOPE-1\" })|no output named" "move_window(2, { window = \"$W\", slot = 9 })|no slot 9" \
        "move_window(9, { window = \"$W\" })|no desktop 9" "move_window(2, { window = \"$W\", x = 1 })|together" \
        "focus_window(\"0x1\")|no window 0x1"; do
        out=$(vdm "${call%%|*}")
        check "${call%%|*} fails (${out:0:70})" grep -q "${call#*|}" <<<"$out"
    done
    expect_win_ws "failed moves change nothing" "$W" 103

    vdm "move_window(2, { window = \"$W\", slot = 1 })" >/dev/null
    expect_win_ws "test window back home" "$W" 102
    vdm 'switch(1)' >/dev/null

    # Swap: A on workspace 1, B = W on 102, C on 2.
    A=$(hcj clients | jq -r '[.[] | select(.workspace.id == 1)][0].address')
    C=$(hcj clients | jq -r '[.[] | select(.workspace.id == 2)][0].address')
    cursor_before=$(cursor)
    out=$(hc vdctl swap window=$A with=$W)
    check "swap answers ok ($out)" test "$out" = ok
    expect_win_ws "swap across workspaces: A takes B's place" "$A" 102
    expect_win_ws "and B takes A's place" "$W" 1
    check "the cursor does not move" test "$(cursor)" = "$cursor_before"
    vdm "swap_windows(\"$A\", \"$W\")" >/dev/null
    expect_win_ws "swapped back (Lua)" "$A" 1
    vdm "move_window(1, { window = \"$W\", slot = 0 })" >/dev/null
    expect_win_ws "B joins A on workspace 1" "$W" 1
    at_a=$(win_json "$A" | jq -c .at) at_b=$(win_json "$W" | jq -c .at)
    hc vdctl swap window=$A with=$W >/dev/null
    wait_for "positions exchanged" "[ \"\$(win_json $A | jq -c .at)\" = '$at_b' ]" 2
    check "swap on one workspace exchanges positions ($at_a ↔ $at_b)" \
        test "$(win_json "$A" | jq -c .at)|$(win_json "$W" | jq -c .at)" = "$at_b|$at_a"
    # Maximized here, on a shown workspace: dispatchers ignore windows on hidden ones.
    hc dispatch "hl.dsp.window.fullscreen({ action = \"set\", mode = \"maximized\", window = \"address:$A\" })" >/dev/null
    wait_for "A maximized" "win_json $A | jq -e '.fullscreen == 1' >/dev/null"
    check "a maximized window cannot be swapped" jqok '.code == "not_applicable"' <<<"$(hcj vdctl swap window=$A with=$C)"
    hc dispatch "hl.dsp.window.fullscreen({ action = \"unset\", mode = \"maximized\", window = \"address:$A\" })" >/dev/null
    wait_for "A no longer maximized" "win_json $A | jq -e '.fullscreen == 0' >/dev/null"
    hc dispatch "hl.dsp.window.float({ action = \"set\", window = \"address:$W\" })" >/dev/null
    wait_for "W floating" "win_json $W | jq -e .floating >/dev/null"
    check "a floating window cannot be swapped" jqok '.code == "not_applicable"' <<<"$(hcj vdctl swap window=$A with=$W)"
    hc dispatch "hl.dsp.window.float({ action = \"unset\", window = \"address:$W\" })" >/dev/null
    check "a window with itself is a no-op" test "$(hc vdctl swap window=$A with=$A)" = ok
    vdm "move_window(2, { window = \"$W\", slot = 1 })" >/dev/null
    expect_win_ws "B back home" "$W" 102
fi

section "application rules"
win_by_class() { hcj clients | jq -r --arg c "$1" '[.[] | select(.class == $c)] | last | .address // empty'; }
KITTY_NOCONFIRM="-o confirm_os_window_close=0" # close at once, even while the shell starts
open_class() { # open_class <class>: kitty with that class, through Hyprland's own exec
    hc eval "hl.exec_cmd(\"kitty $KITTY_NOCONFIRM --class $1\")" >/dev/null
    wait_for "window of class $1" "[ -n \"\$(win_by_class $1)\" ]" 10
}
close_class() { # closes every window of class $1 (at most 5)
    local a out tries=0
    while a=$(win_by_class "$1") && [ -n "$a" ] && [ $tries -lt 5 ]; do
        tries=$((tries + 1))
        out=$(hc dispatch "hl.dsp.window.close({ window = \"address:$a\" })")
        wait_for "class $1 closed" "[ \"\$(win_by_class $1)\" != \"$a\" ]" 5 || info "close $a: $out"
    done
}
if [ "$TEST_WINDOWS" -eq 1 ]; then
    extra_config 'vdm.app_rule({ name = "slot", match = { class = "vdmtest1" }, desktop = 3, slot = 1 })
vdm.app_rule({ name = "focused", match = { class = "vdmtest2" }, desktop = 4 })
vdm.app_rule({ match = { class = "vdmtest3" }, desktop = 2, output = "WAYLAND-3" })
vdm.app_rule({ name = "follow", match = { class = "vdmtest4" }, desktop = 5, group = "main", follow = true })'
    reload_config
    check "no configuration errors ($(config_errors | head -1))" test -z "$(config_errors)"
    rules=$(hcj vdrules)
    check "vdrules answers with the schema" schema_ok vdrules <<<"$rules"
    check "vdrules lists the four rules, the unnamed one as 'rule 3'" \
        jqok '[.rules[].name] == ["slot", "focused", "rule 3", "follow"]' <<<"$rules"
    check "slot rule resolved to workspace 103 on WAYLAND-2" \
        jqok '.rules[0] | .workspace == 103 and .output == "WAYLAND-2" and (.fallback | not)' <<<"$rules"
    check "output rule resolved to workspace 202 on WAYLAND-3" jqok '.rules[2].workspace == 202' <<<"$rules"
    check "vdrules text names every rule" grep -q 'rule 3: class=vdmtest3 -> desktop 2 on output WAYLAND-3' <<<"$(hc vdrules)"

    before=$(shown)
    open_class vdmtest1
    A=$(win_by_class vdmtest1)
    expect_win_ws "a window matching the slot rule opens on 103" "$A" 103
    check "silent: nothing switches ($(shown))" test "$(shown)" = "$before"

    hc dispatch 'hl.dsp.focus({ workspace = "201" })' >/dev/null
    wait_for "focus on WAYLAND-3" '[ "$(focused_monitor)" = WAYLAND-3 ]' 3
    wait_for "focused rule follows the focus" "hcj vdrules | jq -e '.rules[1].workspace == 204' >/dev/null" 3
    check "a rule without target follows the focused output (204)" jqok '.rules[1].workspace == 204' <<<"$(hcj vdrules)"
    open_class vdmtest2
    expect_win_ws "and its window opens there" "$(win_by_class vdmtest2)" 204

    vdm 'switch(1)' >/dev/null
    open_class vdmtest4
    expect_win_ws "follow rule: window on 5" "$(win_by_class vdmtest4)" 5
    expect_shown "follow rule: the group switches to desktop 5" "5,105,205"
    vdm 'switch(1)' >/dev/null

    # Re-apply: a window moved away goes back to its rule's workspace.
    vdm "move_window(1, { window = \"$A\", slot = 0 })" >/dev/null
    expect_win_ws "rule window moved away" "$A" 1
    check "apply_rules on one window answers ok" jqok '.ok' <<<"$(hcj vdctl apply_rules window=$A)"
    expect_win_ws "apply_rules puts it back" "$A" 103
    vdm "move_window(2, { window = \"$A\", slot = 2 })" >/dev/null
    vdm 'apply_rules()' >/dev/null
    expect_win_ws "apply_rules() on every window" "$A" 103
    W1=$(hcj clients | jq -r '[.[] | select(.workspace.id == 1)][0].address')
    check "a window no rule matches: not_applicable" jqok '.code == "not_applicable"' <<<"$(hcj vdctl apply_rules window=$W1)"

    # Launch with a target; exec rules win over application rules.
    # hyprctl takes --long options as its own unless they come after "--".
    check "vdctl exec answers ok" test "$(hc vdctl exec desktop=2 slot=2 -- kitty $KITTY_NOCONFIRM --class vdmtest5)" = ok
    wait_for "launched window" '[ -n "$(win_by_class vdmtest5)" ]' 10
    expect_win_ws "exec puts the window on desktop 2 of slot 2" "$(win_by_class vdmtest5)" 202
    close_class vdmtest1
    vdm "exec(\"kitty $KITTY_NOCONFIRM --class vdmtest1\", { desktop = 4, output = \"WAYLAND-1\" })" >/dev/null
    wait_for "launched window" '[ -n "$(win_by_class vdmtest1)" ]' 10
    expect_win_ws "vdm.exec wins over the class rule (4, not 103)" "$(win_by_class vdmtest1)" 4
    check "exec on a missing output: not_found" jqok '.code == "not_found"' \
        <<<"$(vdctl_json '{"op":"exec","command":"true","output":"NOPE-1"}')"
    check "exec with an empty command: bad_argument" jqok '.code == "bad_argument"' \
        <<<"$(vdctl_json '{"op":"exec","command":" "}')"

    # After a reload the rules are installed again.
    reload_config
    open_class vdmtest3
    expect_win_ws "after a reload, the output rule still applies (202)" "$(win_by_class vdmtest3)" 202

    # Configuration errors are reported where the rule is declared.
    extra_config 'vdm.app_rule({ match = { colour = "x" }, desktop = 99 })
vdm.app_rule({ match = { class = "x" }, desktop = 1, slot = 0, group = "g" })'
    reload_config
    errors=$(config_errors)
    for text in "unknown property 'colour'" "no desktop 99" "at most one of slot, output and group"; do
        check "config error: $text" grep -qF "$text" <<<"$errors"
    done
    check "a configuration with errors keeps the previous rules" jqok '.rules | length == 4' <<<"$(hcj vdrules)"
    extra_config ''
    reload_config
    for c in vdmtest1 vdmtest2 vdmtest3 vdmtest4 vdmtest5; do close_class $c; done
    vdm 'switch(1)' >/dev/null
fi

section "create and destroy"
vdm 'switch(1)' >/dev/null
# Destroying desktops moves the windows other sections expect on 2 and 102: put them back after.
home_windows() { hcj clients | jq -r --argjson ws "$1" '.[] | select(.workspace.id == $ws) | .address'; }
HOME_2=$(home_windows 2) HOME_102=$(home_windows 102)
for op in create destroy; do
    out=$(hcj vdctl $op)
    check "$op refused with a fixed number ($(code_of "$out"))" test "$(code_of "$out")" = not_applicable
done
extra_config 'vdm.desktops({ min = 2, max = 7, names = { "Main", "Web", "Code" } })
vdm.app_rule({ name = "later", match = { class = "vdmlater" }, desktop = 6, slot = 1 })'
reload_config
check "no configuration errors with min = 2, max = 7" test -z "$(config_errors)"
check "a rule on a desktop not there yet uses the last one" \
    jqok '.rules[0] | .desktop_fallback and .workspace == 105' <<<"$(hcj vdrules)"
schema_ok vdrules <<<"$(hcj vdrules)" || fail "vdrules does not validate"
events_start
out=$(vdctl_json '{"op":"create","name":"Notes"}')
check "create answers with the new desktop ($out)" jqok '.ok == true and .desktop == 6' <<<"$out"
check "the answer validates" answer_ok "$out"
check "desktop 6 on every lane ($(ws_name 6), $(ws_name 106), $(ws_name 206))" \
    test "$(ws_name 6)|$(ws_name 106)|$(ws_name 206)" = "Notes:0|Notes:1|Notes:2"
check "rules follow the new number (18)" test "$(plugin_rule_count)" -eq 18
check "the rule reaches its desktop once it exists" \
    jqok '.rules[0] | (.desktop_fallback | not) and .workspace == 106' <<<"$(hcj vdrules)"
expect_vdm_event "vdm.desktops for the creation" desktops '.cause == "create" and .desktop == 6 and .count == 6'
check "nothing switches on create ($(shown))" test "$(shown)" = "1,101,201"
vdm 'create()' >/dev/null
check "vdm.create() adds desktop 7, named by its number" \
    jqok '.count == 7 and .desktops[6].name == "7"' <<<"$(hcj vdstatus)"
out=$(hcj vdctl create)
check "create refused at max ($(code_of "$out"))" test "$(code_of "$out")" = not_applicable

WA="" WB=""
if [ "$TEST_WINDOWS" -eq 1 ]; then
    open_class vdmd1
    WA=$(win_by_class vdmd1)
    hc vdctl move 3 window="$WA" slot=1 >/dev/null
    open_class vdmd2
    WB=$(win_by_class vdmd2)
    hc vdctl move 2 window="$WB" slot=0 >/dev/null
    expect_win_ws "window A on desktop 3 of slot 1" "$WA" 103
    expect_win_ws "window B on desktop 2 of slot 0" "$WB" 2
    hc dispatch "hl.dsp.window.fullscreen({ action = \"set\", window = \"address:$WA\" })" >/dev/null
    wait_for "A fullscreen" "win_json $WA | jq -e '.fullscreen != 0' >/dev/null"
fi
vdm 'switch(4)' >/dev/null
expect_shown "group main on desktop 4" "4,104,204"
out=$(hcj vdctl destroy 2)
check "destroy 2 answers ok ($out)" answer_ok "$out"
check "6 desktops, names follow the windows" \
    jqok '.count == 6 and ([.desktops[].name] == ["Main", "Code", "3", "4", "Notes", "6"])' <<<"$(hcj vdstatus)"
expect_shown "the group shows the same windows under number 3" "3,103,203"
check "workspace 2 renamed ($(ws_name 2))" test "$(ws_name 2)" = "Code:0"
expect_vdm_event "vdm.desktops for the destruction" desktops '.cause == "destroy" and .desktop == 2 and .count == 6'
expect_vdm_event "vdm.desktop renumber 4 → 3" desktop '.cause == "renumber" and .previous == 4 and .desktop == 3'
gone() { [ -z "$(ws_json "$1")" ]; }
wait_for "workspaces of desktop 7 destroyed" 'gone 107 && gone 207'
check "workspaces 107 and 207 destroyed" eval 'gone 107 && gone 207'
check "rules follow the new number (18)" test "$(plugin_rule_count)" -eq 18
if [ "$TEST_WINDOWS" -eq 1 ]; then
    expect_win_ws "window A moved down with its desktop" "$WA" 102
    check "window A still fullscreen on its new workspace" jqok '.fullscreen != 0' <<<"$(win_json "$WA")"
    expect_win_ws "window B merged into desktop 1" "$WB" 1
fi
out=$(hcj vdctl destroy current)
check "destroy current answers ok ($out)" answer_ok "$out"
expect_shown "current (3) destroyed: the group shows desktop 2" "2,102,202"
out=$(vdctl_json '{"op":"destroy","desktop":1}')
check "destroy 1 answers ok ($out)" jqok '.ok == true' <<<"$out"
expect_shown "destroy 1: desktop 2 becomes desktop 1" "1,101,201"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    expect_win_ws "window A joins desktop 1" "$WA" 101
    expect_win_ws "window B stays on desktop 1" "$WB" 1
fi
vdm 'destroy(4)' >/dev/null
vdm 'destroy()' >/dev/null
check "down to min (2)" jqok '.count == 2' <<<"$(hcj vdstatus)"
out=$(hcj vdctl destroy)
check "destroy refused at min ($(code_of "$out"))" test "$(code_of "$out")" = not_applicable
out=$(hcj vdctl destroy 5)
check "destroy of a missing desktop ($(code_of "$out"))" test "$(code_of "$out")" = not_found
for request in '{"op":"create"}' '{"op":"create","name":"N"}' '{"op":"destroy"}' '{"op":"destroy","desktop":"current"}' '{"op":"destroy","desktop":2}'; do
    schema_ok vdctl <<<"$request" || fail "request not valid for the schema: $request"
done
check_events_valid
check_seq_consecutive
events_stop
if [ "$TEST_WINDOWS" -eq 1 ]; then
    close_class vdmd1
    close_class vdmd2
fi
extra_config ''
reload_config
check "back to the fixed number" jqok --argjson n "$DESKTOPS" '.count == $n' <<<"$(hcj vdstatus)"
for a in $HOME_2; do hc vdctl move 2 window="$a" slot=0 >/dev/null; done
for a in $HOME_102; do hc vdctl move 2 window="$a" slot=1 >/dev/null; done
check_managed_workspaces
check_windows
vdm 'switch(1)' >/dev/null

section "spare desktops"
extra_config 'vdm.desktops({ min = 1, max = 6, dynamic = { spare = 1, shrink_delay_ms = 300 } })'
reload_config
check "no configuration errors with dynamic" test -z "$(config_errors)"
check "vdstatus reports dynamic" jqok '.dynamic == { "spare": 1, "shrink_delay_ms": 300 } and .max == 6' <<<"$(hcj vdstatus)"
out=$(hcj vdctl create)
check "create refused with dynamic ($(code_of "$out"))" test "$(code_of "$out")" = not_applicable
log_mark
hc dispatch 'hl.dsp.focus({ workspace = "6" })' >/dev/null
wait_for "beyond_count warning" "log_since_mark | grep -q 'beyond_count\\|would be desktop 6'" 3
check "a native change beyond the number is reported" grep -q 'would be desktop 6' <<<"$(log_since_mark)"
check "and not followed" jqok '.groups[] | select(.name == "main") | .active != 6' <<<"$(hcj vdstatus)"
vdm 'switch(1)' >/dev/null
count_is() { hcj vdstatus | jq -e --argjson n "$1" '.count == $n' >/dev/null; }
if [ "$TEST_WINDOWS" -eq 1 ]; then
    # Windows on 1, 2 and 102: desktops 1 and 2 are occupied, one empty desktop stays.
    vdm 'switch(1)' >/dev/null
    wait_for "shrink to 3" 'count_is 3' 3
    check "empty desktops beyond the spare one removed after the delay (3)" count_is 3
    out=$(hcj vdctl destroy 3)
    check "destroying the spare desktop refused ($(code_of "$out"))" test "$(code_of "$out")" = not_applicable
    events_start
    open_class vdms1
    WS=$(win_by_class vdms1)
    hc vdctl move 3 window="$WS" slot=0 >/dev/null
    wait_for "grow to 4" 'count_is 4' 3
    check "a window on the last empty desktop adds one (4)" count_is 4
    expect_vdm_event "vdm.desktops cause spare" desktops '.cause == "spare" and .desktop == 4 and .count == 4'
    check "workspaces of the new desktop on every lane" eval '[ -n "$(ws_json 4)" ] && [ -n "$(ws_json 104)" ] && [ -n "$(ws_json 204)" ]'
    vdm 'switch(4)' >/dev/null
    close_class vdms1
    sleep 0.8
    check "a shown empty last desktop stays (4)" count_is 4
    vdm 'switch(1)' >/dev/null
    wait_for "shrink to 3 again" 'count_is 3' 3
    check "it goes once its group leaves it (3)" count_is 3
    check_events_valid
    events_stop
fi
extra_config ''
reload_config
check "back to the fixed number after dynamic" jqok --argjson n "$DESKTOPS" '.count == $n and .dynamic == null' <<<"$(hcj vdstatus)"
check_windows

section "notifications"
# A new conflict (user rule on 105) with notify_via = "events": a vdm.notice, no Hyprland
# notification. New message, so the 10 s rate limit does not hide it.
log_mark
events_start
extra_config 'hl.workspace_rule({ workspace = "105", monitor = "WAYLAND-1" }); vdm.defaults({ notify_via = "events" })'
reload_config
expect_vdm_event "rule conflict as vdm.notice (warn, rule_conflict)" notice \
    '.level == "warn" and .code == "rule_conflict" and (.message | test("105"))'
check "no Hyprland notification with notify_via = events" \
    test "$(log_since_mark | grep -c 'shown as a Hyprland notification')" -eq 0
events_stop
check_events_valid
log_mark
extra_config 'hl.workspace_rule({ workspace = "104", monitor = "WAYLAND-1" }); vdm.defaults({ notify_via = "both" })'
reload_config
wait_for "Hyprland notification" "log_since_mark | grep -q 'shown as a Hyprland notification (rule_conflict)'"
check "notify_via = both also notifies in Hyprland" grep -q 'shown as a Hyprland notification (rule_conflict)' <<<"$(log_since_mark)"
extra_config 'vdm.defaults({ notify_via = "telegram" })'
reload_config
check "invalid notify_via reported" grep -q "field 'notify_via'" <<<"$(config_errors)"
extra_config ''
reload_config

section "config reload"
vdm 'switch(4)' >/dev/null
log_mark
hc reload >/dev/null
sleep 1
expect_shown "reload keeps the active desktop" "4,104,204"
check "runtime names dropped on reload ($(ws_name 2))" test "$(ws_name 2)" = "2:0"
vdm 'switch("next")' >/dev/null
expect_shown "and the model agrees (next → 5)" "5,105,205"
vdm 'switch(1)' >/dev/null
check "compositor alive after reload" alive
check "plugin still loaded" plugin_loaded
check_managed_workspaces
check_user_rules_untouched
check_rule_conflicts
check_windows

section "desktop properties"
# plugin_rule <id>: the plugin's own rule of workspace <id> (its default name ends in :<slot>).
plugin_rule() {
    hcj workspacerules | jq -c --arg w "$1" '[.[] | select(.workspaceString == $w and .enabled != false
        and ((.defaultName // "") | test(":[0-9]+$")))] | last'
}
tiled_layout() { ws_json "$1" | jq -r .tiledLayout; }
wallpapers_of() { event_payload vdm.wallpapers | jq -r '[.outputs[] | .wallpaper // "-"] | join(",")'; }
default_layout=$(tiled_layout 1)
vdm 'switch(1)' >/dev/null
events_start
extra_config 'vdm.desktops({ wallpaper = "~/default.jpg", gaps_out = 0 })
vdm.desktop(2, { layout = "master", layout_opts = { orientation = "left" }, gaps_in = "1 2",
                 border_size = 0, no_shadow = true, wallpaper = "/w/two.jpg" })'
reload_config
check "no configuration errors" test -z "$(config_errors)"
rule=$(plugin_rule 2)
check "desktop 2's rule carries its properties ($rule)" \
    jqok '.gapsIn == [1,2,1,2] and .gapsOut == [0,0,0,0] and .borderSize == 0 and .shadow == false' <<<"$rule"
check "desktop 2's rule on lane 2 too" jqok '.gapsIn == [1,2,1,2]' <<<"$(plugin_rule 202)"
rule=$(plugin_rule 3)
check "desktop 3 has the defaults only ($rule)" jqok '.gapsOut == [0,0,0,0] and (has("gapsIn") | not) and (has("borderSize") | not)' <<<"$rule"
wait_for "layout of desktop 2" '[ "$(tiled_layout 2)" = master ]'
check "desktop 2 is laid out with master ($(tiled_layout 2))" test "$(tiled_layout 2)" = master
check "desktop 1 keeps the default layout ($(tiled_layout 1))" test "$(tiled_layout 1)" = "$default_layout"
status=$(hcj vdstatus)
check "vdstatus validates against the schema" schema_ok vdstatus <<<"$status"
check "vdstatus desktops[1].properties" \
    jqok '.desktops[1].properties | .layout == "master" and .layout_opts.orientation == "left" and .wallpaper == "/w/two.jpg"' <<<"$status"
check "the home directory is expanded" jqok --arg h "$HOME/default.jpg" '.desktops[0].properties.wallpaper == $h' <<<"$status"
check "vdstatus slots[].wallpaper" jqok --arg h "$HOME/default.jpg" '[.slots[].wallpaper] | all(. == $h)' <<<"$status"
expect_vdm_event "vdm.wallpapers after the reload" wallpapers "[.outputs[].wallpaper] | all(. == \"$HOME/default.jpg\")"

events_start
vdm 'switch(2)' >/dev/null
expect_vdm_event "switching to desktop 2 changes the wallpapers" wallpapers '[.outputs[] | .desktop == 2 and .wallpaper == "/w/two.jpg"] | all'
n=$(vdm_events | grep -c '^vdm.wallpapers>>')
vdm 'switch(2)' >/dev/null
hc vdctl desktop 2 set decorate=true >/dev/null
sleep 0.5
check "no vdm.wallpapers when no wallpaper changes" test "$(vdm_events | grep -c '^vdm.wallpapers>>')" -eq "$n"

events_start
out=$(hc vdctl desktop current set layout=dwindle gaps_out=4,8 wallpaper=/w/night.jpg)
check "vdctl desktop current set ($out)" test "$out" = ok
wait_for "runtime layout" '[ "$(tiled_layout 2)" = dwindle ]'
check "the runtime layout applies at once ($(tiled_layout 2))" test "$(tiled_layout 2)" = dwindle
check "the runtime gaps are in the rule" jqok '.gapsOut == [4,8,4,8] and .gapsIn == [1,2,1,2]' <<<"$(plugin_rule 102)"
expect_vdm_event "vdm.desktops with cause properties" desktops '.cause == "properties" and .desktop == 2'
expect_vdm_event "vdm.wallpapers with the runtime wallpaper" wallpapers '[.outputs[].wallpaper] | all(. == "/w/night.jpg")'
check "vdstatus lists the runtime fields" \
    jqok '.desktops[1].runtime == ["layout", "gaps_out", "decorate", "wallpaper"]' <<<"$(hcj vdstatus)"
answer=$(vdctl_json '{"op":"desktop","desktop":2,"reset":["layout"]}')
check "JSON reset ($answer)" jqok '.ok == true' <<<"$answer"
wait_for "configured layout back" '[ "$(tiled_layout 2)" = master ]'
check "reset gives back the configured layout ($(tiled_layout 2))" test "$(tiled_layout 2)" = master
out=$(vdm 'set_properties(3, { border_size = 7 })')
check "vdm.set_properties ($out)" jqok '.borderSize == 7' <<<"$(plugin_rule 3)"
out=$(vdm 'reset_properties(3)')
check "vdm.reset_properties" jqok 'has("borderSize") | not' <<<"$(plugin_rule 3)"
for bad in 'desktop 9 set layout=master|no desktop 9' 'desktop 2 set gaps_in=-1|negative' \
           'desktop 2 set colour=red|no property'; do
    out=$(hc vdctl "${bad%%|*}")
    check "vdctl ${bad%%|*} fails (${out:0:50})" grep -q "${bad#*|}" <<<"$out"
done
out=$(vdm 'set_properties(2, { border_size = "x" })')
check "vdm.set_properties with a wrong value fails (${out:0:60})" grep -q "border_size" <<<"$out"
check_events_valid

extra_config 'vdm.desktop(2, { layout = "master" })'
reload_config
check "vdm.desktop before vdm.desktops reported" grep -q "call vdm.desktops first" <<<"$(config_errors)"
extra_config 'vdm.desktops({}); vdm.desktop(9, { layout = "master" }); vdm.desktop(2, {}); vdm.desktop(2, {})
vdm.desktop(3, { gaps_in = "a" })'
reload_config
errors=$(config_errors)
check "desktop out of range reported" grep -q "vdm.desktop(9): the first argument must be a desktop number from 1 to $DESKTOPS" <<<"$errors"
check "second vdm.desktop for a desktop reported" grep -q "vdm.desktop(2): called more than once" <<<"$errors"
check "wrong gaps reported" grep -q "vdm.desktop(3): field 'gaps_in'" <<<"$errors"
extra_config ''
reload_config
check "no configuration errors after the fix" test -z "$(config_errors)"
check "a reload drops the runtime properties" jqok '[.desktops[] | .runtime | length] | all(. == 0)' <<<"$(hcj vdstatus)"
check "no property left in the rules" jqok 'has("gapsOut") or has("gapsIn") or has("borderSize") | not' <<<"$(plugin_rule 2)"
wait_for "default layout back" '[ "$(tiled_layout 2)" = "$default_layout" ]'
check "desktop 2 back to the default layout ($(tiled_layout 2))" test "$(tiled_layout 2)" = "$default_layout"
vdm 'switch(1)' >/dev/null
check_managed_workspaces

section "scratchpads"
# Destroying desktop 2 moves the windows other sections expect on 2 and 102: put them back after.
SP_HOME_2=$(home_windows 2) SP_HOME_102=$(home_windows 102)
sp_wins() { hcj clients | jq -r --arg w "special:$1" '[.[] | select(.workspace.name == $w) | .address] | join(" ")'; }
sp_open() { hcj monitors | jq -r --arg m "$1" '.[] | select(.name == $m) | .specialWorkspace.name'; }
focus_mon() { hc dispatch "hl.dsp.focus({ monitor = \"$1\" })" >/dev/null; wait_for "focus on $1" "[ \"\$(focused_monitor)\" = $1 ]"; }
vdm 'switch(1)' >/dev/null
extra_config "vdm.desktops({ min = 1, max = 7 })
vdm.scratchpad(\"term\", { exec = \"kitty $KITTY_NOCONFIRM --class vdmscratch\" })
vdm.scratchpad(\"notes\")
hl.window_rule({ match = { class = \"vdmscratchbig\" }, float = true })"
reload_config
check "no configuration errors with two scratchpads" test -z "$(config_errors)"
status=$(hcj vdstatus)
check "vdstatus validates against the schema" schema_ok vdstatus <<<"$status"
check "vdstatus lists the scratchpads" \
    jqok '[.scratchpads[].name] == ["term", "notes"] and (.scratchpads[0].exec | test("vdmscratch")) and .scratchpads[1].exec == null' <<<"$status"
check "no scratchpad open ($(hcj vdstatus | jq -c '[.slots[].scratchpad]'))" jqok '[.slots[].scratchpad] | all(. == null)' <<<"$status"

focus_mon WAYLAND-1
events_start
out=$(hc vdctl scratchpad toggle term)
check "toggle answers ok ($out)" test "$out" = ok
wait_for "the command's window in the scratchpad" '[ -n "$(sp_wins vdm-1-term)" ]' 10
check "the command ran into special:vdm-1-term ($(sp_wins vdm-1-term))" test -n "$(sp_wins vdm-1-term)"
check "special:vdm-1-term open on WAYLAND-1 ($(sp_open WAYLAND-1))" test "$(sp_open WAYLAND-1)" = special:vdm-1-term
expect_vdm_event "vdm.scratchpad open by toggle" scratchpad '.desktop == 1 and .name == "term" and .connector == "WAYLAND-1" and .open and .cause == "toggle"'
status=$(hcj vdstatus)
check "vdstatus slot 0 shows it open" jqok '.slots[0].scratchpad == {"desktop": 1, "name": "term"}' <<<"$status"
check "vdstatus desktop 1 has a window in it" jqok '.desktops[0].scratchpads == [{"name": "term", "windows": 1}]' <<<"$status"
win=$(hcj vdwindows)
check "vdwindows validates against the schema" schema_ok vdwindows <<<"$win"
check "vdwindows lists it, open on WAYLAND-1" jqok '.desktops[0].scratchpads[0] | .name == "term" and .open == "WAYLAND-1" and (.windows | length) == 1' <<<"$win"
T1=$(sp_wins vdm-1-term)

hc vdctl scratchpad toggle term >/dev/null
wait_for "closed" '[ -z "$(sp_open WAYLAND-1)" ]'
check "toggle again closes it" test -z "$(sp_open WAYLAND-1)"
check "its window stays in it" test "$(sp_wins vdm-1-term)" = "$T1"
expect_vdm_event "vdm.scratchpad closed by toggle" scratchpad '.desktop == 1 and .open == false and .cause == "toggle"'
hc vdctl scratchpad toggle term >/dev/null
wait_for "open again" '[ "$(sp_open WAYLAND-1)" = special:vdm-1-term ]'
check "toggle with a window does not run the command again" test "$(sp_wins vdm-1-term)" = "$T1"

focus_mon WAYLAND-2
events_start
hc vdctl scratchpad toggle term >/dev/null
wait_for "moved to WAYLAND-2" '[ "$(sp_open WAYLAND-2)" = special:vdm-1-term ]'
check "toggled from another output it moves there" test "$(sp_open WAYLAND-2)|$(sp_open WAYLAND-1)" = "special:vdm-1-term|"
expect_vdm_event "vdm.scratchpad closed on WAYLAND-1" scratchpad '.connector == "WAYLAND-1" and .open == false'
expect_vdm_event "vdm.scratchpad open on WAYLAND-2" scratchpad '.connector == "WAYLAND-2" and .open'

events_start
vdm 'switch(2)' >/dev/null
wait_for "closed by the switch" '[ -z "$(sp_open WAYLAND-2)" ]'
check "a switch closes the left desktop's scratchpad" test -z "$(sp_open WAYLAND-2)"
expect_vdm_event "vdm.scratchpad closed by the switch" scratchpad '.desktop == 1 and .open == false and .cause == "switch"'
hc dispatch 'hl.dsp.workspace.toggle_special("scratch")' >/dev/null
wait_for "user's special" '[ "$(sp_open WAYLAND-2)" = special:scratch ]'
vdm 'switch(3)' >/dev/null
check "the user's own special workspace stays open on a switch" test "$(sp_open WAYLAND-2)" = special:scratch
hc dispatch 'hl.dsp.workspace.toggle_special("scratch")' >/dev/null
vdm 'switch(2)' >/dev/null

out=$(vdctl_json '{"op":"scratchpad","action":"toggle","name":"notes"}')
check "JSON toggle of an empty scratchpad without a command ($out)" jqok '.ok == true' <<<"$out"
wait_for "notes open" '[ "$(sp_open WAYLAND-2)" = special:vdm-2-notes ]'
check "desktop 2's notes open, empty, on WAYLAND-2" test "$(sp_open WAYLAND-2)" = special:vdm-2-notes
hc vdctl scratchpad toggle notes >/dev/null
wait_for "notes closed" '[ -z "$(sp_open WAYLAND-2)" ]'
check "desktop 2's term is not desktop 1's" test -z "$(sp_wins vdm-2-term)"

open_class vdmscratchmove
M=$(win_by_class vdmscratchmove)
events_start
out=$(vdm "move_to_scratchpad(\"notes\", \"$M\")")
wait_for "moved into notes" '[ "$(sp_wins vdm-2-notes)" = "$M" ]'
check "move_to_scratchpad puts the window into desktop 2's notes" test "$(sp_wins vdm-2-notes)" = "$M"
check "the scratchpad is shown where the user is ($(sp_open WAYLAND-2))" test "$(sp_open WAYLAND-2)" = special:vdm-2-notes
check "the window has the focus" test "$(hcj activewindow | jq -r .address)" = "$M"
expect_vdm_event "vdm.scratchpad open by move" scratchpad '.desktop == 2 and .name == "notes" and .open and .cause == "move"'
hc vdctl scratchpad move notes "window=$M" >/dev/null
wait_for "back out" '[ -z "$(sp_wins vdm-2-notes)" ]'
ws=$(win_json "$M" | jq -r .workspace.id)
check "move again takes it back to desktop 2 on the focused output ($ws)" test "$ws" = 102
check "left empty, the scratchpad closes" test -z "$(sp_open WAYLAND-2)"
check "the window keeps the focus" test "$(hcj activewindow | jq -r .address)" = "$M"
# A floating window bigger than the output is fitted in it: a kitty asking for 3000×2000 covers the
# output from outside it, as one remembering its size from a bigger display does.
hc eval "hl.exec_cmd(\"kitty $KITTY_NOCONFIRM -o remember_window_size=no -o initial_window_width=3000 -o initial_window_height=2000 --class vdmscratchbig\")" >/dev/null
wait_for "window of class vdmscratchbig" '[ -n "$(win_by_class vdmscratchbig)" ]' 10
BIG=$(win_by_class vdmscratchbig)
inside() { # inside <address> <monitor>: the window's box is within the monitor's
    jq -e -n --argjson w "$(win_json "$1")" --argjson m "$(mon_json "$2")" \
        '$w.at[0] >= $m.x and $w.at[1] >= $m.y and $w.at[0] + $w.size[0] <= $m.x + $m.width and $w.at[1] + $w.size[1] <= $m.y + $m.height' >/dev/null
}
check "the window is bigger than the output ($(win_json "$BIG" | jq -c '{at, size, floating}'))" not inside "$BIG" WAYLAND-2
hc vdctl scratchpad move notes "window=$BIG" >/dev/null
wait_for "big in notes" '[ "$(sp_wins vdm-2-notes)" = "$BIG" ]'
wait_for "big fitted" "inside $BIG WAYLAND-2"
check "a floating window bigger than the output is fitted in it ($(win_json "$BIG" | jq -c '{at, size}'))" inside "$BIG" WAYLAND-2
hc vdctl scratchpad move notes "window=$BIG" >/dev/null
wait_for "big out" '[ -z "$(sp_wins vdm-2-notes)" ]'
check "and stays fitted out of it" inside "$BIG" WAYLAND-2
close_class vdmscratchbig

out=$(vdctl_json '{"op":"scratchpad","action":"toggle","name":"nope"}')
check "an undeclared scratchpad is not_found ($(code_of "$out"))" test "$(code_of "$out")" = not_found
out=$(hc vdctl scratchpad toggle No)
check "a bad name is refused (${out:0:40})" grep -q "only a-z" <<<"$out"

events_start
hc dispatch 'hl.dsp.workspace.toggle_special("vdm-1-term")' >/dev/null
expect_vdm_event "a native toggle of a scratchpad is reported" scratchpad '.desktop == 1 and .name == "term" and .open and .cause == "native"'
hc dispatch 'hl.dsp.workspace.toggle_special("vdm-1-term")' >/dev/null
wait_for "native close" '[ -z "$(sp_open WAYLAND-2)" ]'

# Destroy: desktop 2's scratchpad merges into desktop 1's, desktop 3's becomes desktop 2's.
hc vdctl scratchpad move notes "window=$M" >/dev/null
wait_for "M in 2-notes" '[ "$(sp_wins vdm-2-notes)" = "$M" ]'
vdm 'switch(3)' >/dev/null
hc vdctl scratchpad toggle term >/dev/null
wait_for "3-term window" '[ -n "$(sp_wins vdm-3-term)" ]' 10
T3=$(sp_wins vdm-3-term)
check "desktop 3's term is open on WAYLAND-2" test "$(sp_open WAYLAND-2)" = special:vdm-3-term
check "a scratchpad window keeps its desktop occupied" jqok '.desktops[2].scratchpads[0].windows == 1' <<<"$(hcj vdstatus)"
events_start
out=$(hc vdctl destroy 2)
check "destroy 2 ($out)" test "$out" = ok
wait_for "renumbered" '[ "$(sp_wins vdm-2-term)" = "$T3" ]'
check "desktop 2's notes merged into desktop 1's ($(sp_wins vdm-1-notes))" test "$(sp_wins vdm-1-notes)" = "$M"
check "desktop 3's term is now desktop 2's ($(sp_wins vdm-2-term))" test "$(sp_wins vdm-2-term)" = "$T3"
check "desktop 1's term kept its window" test "$(sp_wins vdm-1-term)" = "$T1"
check "the open scratchpad stays open under its new number ($(sp_open WAYLAND-2))" test "$(sp_open WAYLAND-2)" = special:vdm-2-term
expect_vdm_event "vdm.scratchpad with cause destroy" scratchpad '.desktop == 2 and .name == "term" and .open and .cause == "destroy"'

reload_config
check "a reload keeps the windows in their scratchpads" test "$(sp_wins vdm-1-term)|$(sp_wins vdm-2-term)" = "$T1|$T3"
check_events_valid

# Clean up: every scratchpad window closed, the configuration as before.
for w in $T1 $T3 $M; do
    hc dispatch "hl.dsp.window.close({ window = \"address:$w\" })" >/dev/null
done
wait_for "scratchpad windows closed" '[ -z "$(hcj clients | jq -r ".[] | select(.workspace.name | startswith(\"special:vdm-\")) | .address")" ]' 5
check "no scratchpad window left" test -z "$(hcj clients | jq -r '.[] | select(.workspace.name | startswith("special:vdm-")) | .address')"
close_class vdmscratchmove
extra_config 'vdm.scratchpad("Bad"); vdm.scratchpad("x"); vdm.scratchpad("x"); vdm.scratchpad("y", { size = 1 })'
reload_config
errors=$(config_errors)
check "a bad scratchpad name is reported" grep -q 'vdm.scratchpad("Bad"): .*only a-z' <<<"$errors"
check "a second declaration is reported" grep -q 'vdm.scratchpad("x"): declared more than once' <<<"$errors"
check "an unknown field is reported" grep -q "vdm.scratchpad(\"y\"): field 'size': unknown field" <<<"$errors"
extra_config ''
reload_config
check "no configuration errors after the fix" test -z "$(config_errors)"
for a in $SP_HOME_2; do hc vdctl move 2 window="$a" slot=0 >/dev/null; done
for a in $SP_HOME_102; do hc vdctl move 2 window="$a" slot=1 >/dev/null; done
vdm 'switch(1)' >/dev/null
check_managed_workspaces

section "sticky windows"
vdm 'switch(1)' >/dev/null
st_on() { win_json "$1" | jq -r .pinned; }
st_sticky() { hcj vdwindows | jq -r --arg a "$1" '[.desktops[].slots[].windows[] | select(.address == $a) | .sticky] | first // "absent"'; }
extra_config 'vdm.app_rule({ name = "sticky player", match = { class = "vdmstickyrule" }, sticky = true })
vdm.scratchpad("term")'
reload_config
check "no configuration errors with a sticky rule" test -z "$(config_errors)"
rules=$(hcj vdrules)
check "vdrules validates against the schema" schema_ok vdrules <<<"$rules"
check "vdrules marks the rule sticky, with no desktop or workspace" \
    jqok '.rules[] | select(.name == "sticky player") | .sticky and .desktop == null and .workspace == null and .error == null' <<<"$rules"
check "vdrules text form says sticky" grep -q "sticky player: class=vdmstickyrule -> sticky" <<<"$(hc vdrules)"

# A floating window on WAYLAND-1: pinned by the plugin, it follows the switches.
focus_mon WAYLAND-1
open_class vdmstickyfloat
F=$(win_by_class vdmstickyfloat)
hc dispatch "hl.dsp.window.float({ action = \"set\", window = \"address:$F\" })" >/dev/null
events_start
out=$(hc vdctl sticky on window="$F")
check "vdctl sticky on answers ok ($out)" test "$out" = ok
# kitty opens maximized here: Hyprland pins no fullscreen or maximized window, the plugin moves it.
if [ "$(win_json "$F" | jq -r .fullscreen)" != 0 ]; then
    check "a maximized sticky window is not pinned" test "$(st_on "$F")" = false
    vdm 'switch(2)' >/dev/null
    expect_win_ws "it follows the switch all the same" "$F" 2
    vdm 'switch(1)' >/dev/null
    expect_win_ws "and back" "$F" 1
    hc dispatch "hl.dsp.window.fullscreen({ action = \"unset\", mode = \"maximized\", window = \"address:$F\" })" >/dev/null
fi
wait_for "pinned" '[ "$(st_on $F)" = true ]'
check "a floating sticky window is pinned ($(win_json "$F" | jq -c "{floating, pinned, fullscreen}"))" test "$(st_on "$F")" = true
expect_vdm_event "vdm.sticky on, cause toggle" sticky ".address == \"$F\" and .sticky and .connector == \"WAYLAND-1\" and .cause == \"toggle\""
status=$(hcj vdstatus)
check "vdstatus validates against the schema" schema_ok vdstatus <<<"$status"
check "vdstatus lists the sticky window" jqok --arg a "$F" '.sticky == [{"address": $a, "connector": "WAYLAND-1"}]' <<<"$status"
check "vdstatus text form counts it" grep -q "sticky: 1 window(s)" <<<"$(hc vdstatus)"
win=$(hcj vdwindows)
check "vdwindows validates against the schema" schema_ok vdwindows <<<"$win"
check "vdwindows marks it sticky" test "$(st_sticky "$F")" = true
vdm 'switch(3)' >/dev/null
expect_win_ws "the floating sticky window follows the switch" "$F" 3

# A tiled window on WAYLAND-2: moved by the plugin, focused, before the new desktop shows.
focus_mon WAYLAND-2
open_class vdmstickytiled
T=$(win_by_class vdmstickytiled)
open_class vdmstickyother
O=$(win_by_class vdmstickyother)
hc dispatch "hl.dsp.focus({ window = \"address:$T\" })" >/dev/null
vdm 'toggle_sticky()' >/dev/null
wait_for "sticky" '[ "$(st_sticky $T)" = true ]'
check "toggle_sticky makes the focused tiled window sticky" test "$(st_sticky "$T")" = true
check "a tiled sticky window is not pinned" test "$(st_on "$T")" = false
vdm 'switch(4)' >/dev/null
expect_win_ws "the tiled sticky window follows the switch on WAYLAND-2" "$T" 104
expect_win_ws "the floating one too, on WAYLAND-1" "$F" 4
check "the other window stays on desktop 3 ($(win_ws "$O"))" test "$(win_ws "$O")" = 103
check "the tiled sticky window stays tiled" test "$(win_json "$T" | jq -r .floating)" = false
check "it keeps the focus ($(hcj activewindow | jq -r .address))" test "$(hcj activewindow | jq -r .address)" = "$T"

# Floating and fullscreen changes.
hc dispatch "hl.dsp.window.float({ action = \"set\", window = \"address:$T\" })" >/dev/null
wait_for "pinned when floating" '[ "$(st_on $T)" = true ]'
check "made floating, it is pinned" test "$(st_on "$T")" = true
hc dispatch "hl.dsp.window.float({ action = \"unset\", window = \"address:$T\" })" >/dev/null
wait_for "unpinned when tiled" '[ "$(st_on $T)" = false ]'
check "made tiled again, it is not pinned" test "$(st_on "$T")" = false
hc dispatch "hl.dsp.window.fullscreen({ action = \"set\", window = \"address:$T\" })" >/dev/null
vdm 'switch(5)' >/dev/null
expect_win_ws "a fullscreen sticky window follows" "$T" 105
check "it stays fullscreen" test "$(win_json "$T" | jq -r .fullscreen)" = 2
hc dispatch "hl.dsp.window.fullscreen({ action = \"unset\", window = \"address:$T\" })" >/dev/null

# A native change, followed by the group.
hc dispatch 'hl.dsp.focus({ workspace = "102" })' >/dev/null
expect_win_ws "after a native change the tiled sticky window is on desktop 2" "$T" 102
expect_win_ws "and the floating one" "$F" 2

# Moved to a desktop: ordinary again.
events_start
out=$(hc vdctl move 3 window="$T")
check "move answers ok ($out)" test "$out" = ok
expect_vdm_event "vdm.sticky off, cause move" sticky ".address == \"$T\" and (.sticky | not) and .cause == \"move\""
expect_win_ws "the window moved to desktop 3" "$T" 103
vdm 'switch(1)' >/dev/null
expect_win_ws "and stays there on the next switch" "$T" 103
out=$(vdctl_json "{\"op\":\"sticky\",\"action\":\"off\",\"window\":\"$F\"}")
check "JSON sticky off ($out)" jqok '.ok == true' <<<"$out"
wait_for "unpinned" '[ "$(st_on $F)" = false ]'
check "sticky off unpins it, where it is ($(win_ws "$F"))" test "$(st_on "$F")|$(win_ws "$F")" = "false|1"
check "vdstatus lists no sticky window" jqok '.sticky == []' <<<"$(hcj vdstatus)"

# A rule, then a scratchpad.
events_start
open_class vdmstickyrule
SR=$(win_by_class vdmstickyrule)
expect_vdm_event "vdm.sticky on, cause rule" sticky ".address == \"$SR\" and .sticky and .cause == \"rule\""
check "the rule tags the window" jqok 'any(.tags[]; startswith("vdm-sticky"))' <<<"$(win_json "$SR")"
SR_WS=$(win_ws "$SR")
vdm 'switch(2)' >/dev/null
expect_win_ws "a window made sticky by the rule follows the switch" "$SR" "$((SR_WS - SR_WS % 100 + 2))"
vdm "move_to_scratchpad(\"term\", \"$SR\")" >/dev/null
expect_vdm_event "vdm.sticky off, cause scratchpad" sticky ".address == \"$SR\" and (.sticky | not) and .cause == \"scratchpad\""
out=$(hcj vdctl sticky on window="$SR")
check "a window in a scratchpad cannot be sticky ($(code_of "$out"))" test "$(code_of "$out")" = not_applicable
out=$(hcj vdctl sticky on window=0xdead)
check "an unknown window is not_found ($(code_of "$out"))" test "$(code_of "$out")" = not_found
check "a bad action is refused" grep -q "not on, off or toggle" <<<"$(hc vdctl sticky pin)"

# Closed while sticky.
vdm 'switch(1)' >/dev/null
hc vdctl sticky on window="$O" >/dev/null
events_start
close_class vdmstickyother
expect_vdm_event "vdm.sticky off, cause closed" sticky ".address == \"$O\" and (.sticky | not) and .cause == \"closed\" and .connector == null"
check_events_valid

for c in vdmstickyfloat vdmstickytiled vdmstickyrule; do close_class $c; done
extra_config ''
reload_config
vdm 'switch(1)' >/dev/null
check_managed_workspaces

section "monitor hot-plug"
extra_config 'vdm.defaults({ notify_via = "events" })'
reload_config
vdm 'switch(3)' >/dev/null
hc output create wayland >/dev/null
wait_for "4th monitor" '[ "$(hcj monitors | jq length)" -eq 4 ]'
extra=$(hcj monitors | jq -r '.[].name' | grep -vxF -f <(printf '%s\n' "${MONITOR_NAMES[@]}") | head -1)
info "added $extra (slot 3, lane 3)"
wait_for "rules of lane 3" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * 4)) ]'
check "lane 3 rules installed ($(plugin_rule_count))" test "$(plugin_rule_count)" -eq $((DESKTOPS * 4))
check "new output shows the group's desktop (303)" jqok '.activeWorkspace.id == 303' <<<"$(mon_json "$extra")"
check "workspaces 301-305 on $extra" jqok --arg m "$extra" \
    '[.[] | select(.id >= 301 and .id <= 305 and .monitor == $m)] | length == 5' <<<"$(hcj workspaces)"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    W2=$(hcj clients | jq -r '[.[] | select(.workspace.id == 102)][0].address')
    vdm "move_window(2, { window = \"$W2\", output = \"$extra\" })" >/dev/null
    expect_win_ws "window parked on the new output" "$W2" 302
fi
# Removing an output starts a transition: commands in the same batch wait for it to end.
events_start
out=$(hc --batch "output remove $extra ; vdctl switch 2 ; vdctl switch 1 output=$extra")
check "commands during the transition answer ok (queued) ($(grep -c 'ok (queued)' <<<"$out"))" \
    test "$(grep -c 'ok (queued)' <<<"$out")" -eq 2
wait_for "back to 3 monitors" '[ "$(hcj monitors | jq length)" -eq 3 ]'
expect_shown "queued switch applied once the outputs settle" "2,102,202"
expect_vdm_event "a queued command that fails becomes a vdm.notice" notice \
    '.level == "error" and .code == "not_found"'
events_stop
check "compositor alive after hot-plug" alive
wait_for "lane 3 released" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * 3)) ]'
check "lane 3 rules released ($(plugin_rule_count))" test "$(plugin_rule_count)" -eq $((DESKTOPS * 3))
if [ "$TEST_WINDOWS" -eq 1 ]; then
    expect_win_ws "window of the removed output merged into slot 0, same desktop" "$W2" 2
    vdm "move_window(2, { window = \"$W2\", slot = 1 })" >/dev/null
    expect_win_ws "window back home" "$W2" 102
fi
wait_for "lane 3 workspaces destroyed" "hcj workspaces | jq -e '[.[] | select(.id >= 301 and .id <= 305)] | length == 0' >/dev/null"
check "lane 3 workspaces destroyed" jqok '[.[] | select(.id >= 301 and .id <= 305)] | length == 0' <<<"$(hcj workspaces)"
vdm 'switch(1)' >/dev/null
check_managed_workspaces
extra_config ''
reload_config

section "windows back on their display"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    win_home() { hcj vdwindows | jq -r --arg a "$1" '[.. | objects | select(.address? == $a)][0].home'; }
    win_rel() { hcj vdwindows | jq -r --arg a "$1" '[.. | objects | select(.address? == $a)][0] | "\(.x),\(.y) \(.w)x\(.h)"'; }
    RESTORE_OUTPUTS='vdm.output("one", { connector = "WAYLAND-1" })
vdm.output("two", { connector = "WAYLAND-2" })
vdm.output("three", { connector = "WAYLAND-3" })
vdm.profile("trio", { outputs = { { output = "one" }, { output = "two" }, { output = "three" } } })
vdm.profile("pair", { outputs = { { output = "one" }, { output = "two" }, { output = "three", disabled = true } } })'
    extra_config "vdm.defaults({ notify_via = \"events\" })
$RESTORE_OUTPUTS"
    reload_config
    wait_for "trio" "hcj vdstatus | jq -e '.profile.name == \"trio\"' >/dev/null" 5
    vdm 'switch(1)' >/dev/null
    for c in 1 2 3 4; do open_class vdmhome$c; done
    H1=$(win_by_class vdmhome1) H2=$(win_by_class vdmhome2) H3=$(win_by_class vdmhome3) H4=$(win_by_class vdmhome4)
    vdm "move_window(2, { window = \"$H1\", slot = 2 })" >/dev/null
    vdm "move_window(2, { window = \"$H4\", slot = 2 })" >/dev/null
    hc dispatch "hl.dsp.window.float({ action = \"set\", window = \"address:$H2\" })" >/dev/null
    wait_for "H2 floating" "win_json $H2 | jq -e .floating >/dev/null"
    vdm "move_window(3, { window = \"$H2\", slot = 2, x = 100, y = 50 })" >/dev/null
    vdm "move_window(4, { window = \"$H3\", slot = 2 })" >/dev/null
    hc dispatch "hl.dsp.window.fullscreen({ action = \"set\", window = \"address:$H3\" })" >/dev/null
    wait_for "H3 fullscreen" "win_json $H3 | jq -e '.fullscreen != 0' >/dev/null"
    expect_win_ws "a tiled window on WAYLAND-3, desktop 2" "$H1" 202
    expect_win_ws "a floating window on WAYLAND-3, desktop 3" "$H2" 203
    expect_win_ws "a fullscreen window on WAYLAND-3, desktop 4" "$H3" 204
    h2_before=$(win_rel "$H2")
    info "H2 floating at $h2_before"

    # WAYLAND-3 turned off by a profile: its windows join slot 0 and remember it.
    hc vdctl profile pair >/dev/null
    wait_for "WAYLAND-3 disabled" "hcj monitors all | jq -e '.[] | select(.name == \"WAYLAND-3\") | .disabled' >/dev/null" 5
    wait_for "H1 merged" "[ \"\$(win_ws $H1)\" = 2 ]" 5
    expect_win_ws "merged into slot 0 on the same desktop (tiled)" "$H1" 2
    expect_win_ws "merged (floating)" "$H2" 3
    expect_win_ws "merged (fullscreen)" "$H3" 4
    check "vdwindows: the merged window remembers WAYLAND-3 ($(win_home "$H1"))" test "$(win_home "$H1")" = three
    check "vdwindows with homes validates" schema_ok vdwindows <<<"$(hcj vdwindows)"
    vdm "move_window(2, { window = \"$H4\", slot = 1 })" >/dev/null
    check "a window moved to another display by hand forgets its home ($(win_home "$H4"))" test "$(win_home "$H4")" = null
    vdm "move_window(5, { window = \"$H1\" })" >/dev/null
    check "another desktop of the same display keeps it ($(win_home "$H1"))" test "$(win_home "$H1")" = three

    # Back on: the windows return, each to the desktop it is on now.
    events_start
    hc vdctl profile auto >/dev/null
    wait_for "H1 back" "[ \"\$(win_ws $H1)\" = 205 ]" 5
    expect_win_ws "back on WAYLAND-3, on the desktop it is on now (5)" "$H1" 205
    expect_win_ws "the floating window back" "$H2" 203
    expect_win_ws "the fullscreen window back" "$H3" 204
    expect_win_ws "the window moved by hand stays" "$H4" 102
    check "floating geometry back ($(win_rel "$H2"), was $h2_before)" test "$(win_rel "$H2")" = "$h2_before"
    check "fullscreen back" jqok '.fullscreen != 0' <<<"$(win_json "$H3")"
    check "homes dropped once back" test "$(win_home "$H1")|$(win_home "$H2")|$(win_home "$H3")" = "null|null|null"
    expect_vdm_event "windows_restored notice" notice '.code == "windows_restored" and (.message | test("3 windows back on three"))'
    events_stop

    # restore = false: windows stay where they were merged.
    extra_config "vdm.defaults({ notify_via = \"events\", restore = false })
$RESTORE_OUTPUTS"
    reload_config
    hc vdctl profile pair >/dev/null
    wait_for "H1 merged again" "[ \"\$(win_ws $H1)\" = 5 ]" 5
    check "restore = false records no home ($(win_home "$H1"))" test "$(win_home "$H1")" = null
    hc vdctl profile auto >/dev/null
    wait_for "WAYLAND-3 back" "hcj monitors | jq -e 'any(.[]; .name == \"WAYLAND-3\")' >/dev/null" 5
    sleep 1
    expect_win_ws "restore = false: the window stays on slot 0" "$H1" 5
    for c in 1 2 3 4; do close_class vdmhome$c; done
    extra_config ''
    reload_config
    vdm 'switch(1)' >/dev/null
    check "compositor alive after the restore" alive
fi

section "lid"
check "vdctl lid without a lid output → not_applicable" jqok '.code == "not_applicable"' <<<"$(hcj vdctl lid closed)"
check "vdstatus lid is null without a lid output" jqok '.lid == null' <<<"$(hcj vdstatus)"
extra_config 'vdm.defaults({ notify_via = "events" })
vdm.output("panel", { connector = "WAYLAND-1", lid = true })
vdm.output("two", { connector = "WAYLAND-2" })
vdm.output("three", { connector = "WAYLAND-3" })
vdm.profile("desk", { outputs = { { output = "two" }, { output = "three" }, { output = "panel" } } })
hl.on("vdm.lid.changed", function(closed) print("vdm-lid-event " .. tostring(closed)) end)'
reload_config
wait_for "desk" "hcj vdstatus | jq -e '.profile.name == \"desk\"' >/dev/null" 5
check "vdstatus reports the lid, open" jqok '.lid.output == "panel" and .lid.closed == false' <<<"$(hcj vdstatus)"
check "vdstatus with a lid validates" schema_ok vdstatus <<<"$(hcj vdstatus)"
vdm 'switch(1)' >/dev/null
if [ "$TEST_WINDOWS" -eq 1 ]; then
    open_class vdmlid
    WL=$(win_by_class vdmlid)
    vdm "move_window(3, { window = \"$WL\", output = \"WAYLAND-1\" })" >/dev/null
    expect_win_ws "a window on the panel (slot 2), desktop 3" "$WL" 203
fi
events_start
log_mark
out=$(hcj vdctl lid closed)
check "vdctl lid closed answers ok ($out)" answer_ok "$out"
expect_vdm_event "vdm.lid closed, manual" lid '.closed == true and .source == "manual"'
wait_for "panel off" "hcj monitors all | jq -e '.[] | select(.name == \"WAYLAND-1\") | .disabled' >/dev/null" 5
check "lid closed: the panel is off" jqok '.[] | select(.name == "WAYLAND-1") | .disabled' <<<"$(hcj monitors all)"
wait_for "two slots" "hcj vdstatus | jq -e '.slots | length == 2' >/dev/null" 5
check "the profile without the panel, exact" jqok '.profile == {"name":"desk","kind":"exact","forced":false} and ([.slots[].connector] == ["WAYLAND-2","WAYLAND-3"])' <<<"$(hcj vdstatus)"
check "vdprofile marks the panel lid_closed" jqok '.outputs[] | select(.connector == "WAYLAND-1") | .lid_closed == true' <<<"$(hcj vdprofile)"
check "vdstatus: lid closed, manual" jqok '.lid.closed == true and .lid.source == "manual"' <<<"$(hcj vdstatus)"
wait_for "Lua lid event" "lua_prints_since_mark | grep -q 'vdm-lid-event true'" 3
check "Lua event vdm.lid.changed(true)" grep -q 'vdm-lid-event true' <<<"$(lua_prints_since_mark)"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    wait_for "panel window merged" "[ \"\$(win_ws $WL)\" = 3 ]" 5
    expect_win_ws "the panel's window merged into slot 0" "$WL" 3
fi
out=$(vdm 'lid("open")')
check "vdm.lid(\"open\") answers ok ($out)" test "$out" = "ok "
expect_vdm_event "vdm.lid open" lid '.closed == false and .source == "manual"'
wait_for "panel on" "hcj monitors | jq -e 'any(.[]; .name == \"WAYLAND-1\")' >/dev/null" 5
wait_for "three slots" "hcj vdstatus | jq -e '.slots | length == 3' >/dev/null" 5
check "lid open: the panel is back in the profile" jqok '[.slots[].connector] == ["WAYLAND-2","WAYLAND-3","WAYLAND-1"]' <<<"$(hcj vdstatus)"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    wait_for "panel window back" "[ \"\$(win_ws $WL)\" = 203 ]" 5
    expect_win_ws "the panel's window back on the panel" "$WL" 203
    close_class vdmlid
fi
# Closed and opened again within the debounce: nothing changes.
profile_events_now() { vdm_events | grep -c '^vdm.profile>>'; }
before=$(profile_events_now)
hc --batch "vdctl lid closed ; vdctl lid open" >/dev/null
sleep 1
check "closed and opened within the debounce: no profile change ($(profile_events_now) vs $before)" test "$(profile_events_now)" -eq "$before"
check "the panel stays on" jqok 'any(.[]; .name == "WAYLAND-1")' <<<"$(hcj monitors)"
vdm 'lid("auto")' >/dev/null
check "lid auto: back to the device state (not manual)" jqok '.lid.source != "manual"' <<<"$(hcj vdstatus)"
check "lid(\"half\") fails" grep -q "usage" <<<"$(vdm 'lid("half")')"
events_stop
check_events_valid
extra_config ''
reload_config
vdm 'switch(1)' >/dev/null

section "monitor profiles"
mon_field() { hcj monitors all | jq -r --arg m "$1" ".[] | select(.name == \$m) | $2"; }
layout_of() { hcj monitors all | jq -c '[sort_by(.name)[] | {name, x, y, scale, disabled}]'; }
initial_layout=$(layout_of)
PROFILE_CONFIG='vdm.output("one", { connector = "WAYLAND-1", mode = "1280x720" })
vdm.output("two", { connector = "WAYLAND-2", mode = "1280x720", scale = 2 })
vdm.output("three", { connector = "WAYLAND-3" })
vdm.profile("trio", { outputs = {
    { output = "one", position = "0x0" },
    { output = "two" },
    { output = "three", disabled = true },
} })'
extra_config "$PROFILE_CONFIG"
reload_config
wait_for "profile applied" '[ "$(mon_field WAYLAND-3 .disabled)" = true ]' 5
check "profile output WAYLAND-3 disabled" test "$(mon_field WAYLAND-3 .disabled)" = true
check "WAYLAND-1 mode 1280x720 at 0,0" test "$(mon_field WAYLAND-1 '"\(.width)x\(.height)@\(.x),\(.y)"')" = "1280x720@0,0"
check "WAYLAND-2 scale 2, auto position right of WAYLAND-1 ($(mon_field WAYLAND-2 '"\(.scale)@\(.x),\(.y)"'))" \
    test "$(mon_field WAYLAND-2 '"\(.scale)@\(.x),\(.y)"')" = "2@1280,0"
check "plugin rules follow the two slots ($(plugin_rule_count))" test "$(plugin_rule_count)" -eq $((DESKTOPS * 2))
monitor_rules_settle
log_mark
reload_config
check "a reload with the same selection causes no modeset" \
    test "$(tail -n "+$((LOG_MARK + 1))" "$LOG_CAPTURE" | grep -c 'Applying monitor rule for')" -eq 0
# Groups, a static output and an output with its own lane.
extra_config 'vdm.output("one", { connector = "WAYLAND-1", mode = "1920x1080" })
vdm.output("two", { connector = "WAYLAND-2", mode = "1280x720" })
vdm.output("three", { connector = "WAYLAND-3", mode = "1920x1080", scale = 1.5, binding = "output", lane = 10 })
vdm.profile("groups", { outputs = {
    { output = "one", position = "0x0" },
    { output = "two", position = "1920x0", group = "side" },
    { output = "three", position = "3200x0", static = true },
} })'
reload_config
wait_for "groups profile" "hcj vdstatus | jq -e '.profile.name == \"groups\"' >/dev/null" 5
status=$(hcj vdstatus)
check "vdstatus validates with groups" schema_ok vdstatus <<<"$status"
check "groups main [0] and side [1]" jqok '[.groups[] | {name, slots}] == [{"name":"main","slots":[0]},{"name":"side","slots":[1]}]' <<<"$status"
check "static output-bound slot: lane 10, group null, workspace 1001" \
    jqok '.slots[2] | .static and .group == null and .binding == "output" and .lane == 10 and .workspace == 1001 and .output == "three"' <<<"$status"
check "reserved range includes lane 10" jqok 'any(.reserved[]; . == {"lane":10,"from":1001,"to":1005})' <<<"$status"
vdm 'switch(1, { group = "main" })' >/dev/null
vdm 'switch(1, { group = "side" })' >/dev/null
expect_shown "each output on its lane" "1,101,1001"
vdm 'switch(3, { group = "side" })' >/dev/null
expect_shown "switching side changes WAYLAND-2 only" "1,103,1001"
vdm 'switch(2, { output = "WAYLAND-1" })' >/dev/null
expect_shown "switching main changes WAYLAND-1 only" "2,103,1001"
check "the static output does not switch" grep -q "does not switch" <<<"$(vdm 'switch(2, { output = "WAYLAND-3" })')"
check "vdm.workspace of an output with its own lane" test "$(vdm 'workspace(4, "three")')" = "ok "
extra_config "$PROFILE_CONFIG"
reload_config
wait_for "trio again" '[ "$(mon_field WAYLAND-3 .disabled)" = true ]' 5

# Manual profile selection.
extra_config "$PROFILE_CONFIG"'
vdm.profile("duo", { outputs = { { output = "one", position = "0x0" }, { output = "two" } } })
vdm.output("ghost", { connector = "WAYLAND-9" })
vdm.profile("absent", { outputs = { { output = "one" }, { output = "ghost" } } })'
reload_config
events_start
out=$(hcj vdctl profile duo)
check "vdctl profile duo answers ok ($out)" jqok '.ok == true' <<<"$out"
expect_vdm_event "forced profile reported in vdm.profile" profile '.name == "duo" and .forced == true and .kind == "partial"'
events_stop
check "vdstatus reports the forced profile" jqok '.profile == {"name":"duo","kind":"partial","forced":true}' <<<"$(hcj vdstatus)"
wait_for "WAYLAND-3 extended" '[ "$(mon_field WAYLAND-3 .disabled)" = false ]' 5
check "WAYLAND-3 is an extra output of duo, extended" test "$(mon_field WAYLAND-3 .disabled)" = false
reload_config
check "the forcing survives a reload" jqok '.profile.forced == true and .profile.name == "duo"' <<<"$(hcj vdstatus)"
check "a profile with a missing output → not_applicable" jqok '.code == "not_applicable"' <<<"$(hcj vdctl profile absent)"
check "an unknown profile → not_found" jqok '.code == "not_found"' <<<"$(hcj vdctl profile nope)"
check "still duo after the refusals" jqok '.profile.name == "duo"' <<<"$(hcj vdstatus)"
vdm 'use_profile("auto")' >/dev/null
check "use_profile(\"auto\") goes back to trio" jqok '.profile == {"name":"trio","kind":"exact","forced":false}' <<<"$(hcj vdstatus)"
hc vdctl profile duo >/dev/null
hc output create wayland >/dev/null
wait_for "forcing dropped by a connection" "hcj vdstatus | jq -e '.profile.forced == false' >/dev/null" 5
check "connecting a display drops the forcing" jqok '.profile.forced == false and .profile.name == "trio"' <<<"$(hcj vdstatus)"
added=$(hcj monitors all | jq -r '.[].name' | grep -vE '^WAYLAND-[123]$' | head -1)
hc output remove "$added" >/dev/null
wait_for "back to 3" '[ "$(hcj monitors all | jq length)" -eq 3 ]' 5
extra_config "$PROFILE_CONFIG"
reload_config
wait_for "trio exact" "hcj vdstatus | jq -e '.profile.kind == \"exact\"' >/dev/null" 5

# A dock: two displays in a burst give one profile change, and so does unplugging them.
profile_events() { vdm_events | grep -c '^vdm.profile>>'; }
events_start
hc --batch "output create wayland ; output create wayland" >/dev/null
wait_for "partial profile" "vdm_events | grep -q '^vdm.profile>>.*\"partial\"'" 5
sleep 1
check "two displays connected in a burst: one vdm.profile ($(profile_events))" test "$(profile_events)" -eq 1
expect_vdm_event "trio with two extras is a partial match" profile '.name == "trio" and .kind == "partial"'
docked=$(hcj monitors all | jq -r '.[].name' | grep -vE '^WAYLAND-[123]$' | tr '\n' ' ')
check "extras extended to the right of the profile" \
    test "$(hcj monitors | jq '[.[] | select(.name != "WAYLAND-1" and .name != "WAYLAND-2") | .x] | min')" -ge 1920
events_stop
events_start
# shellcheck disable=SC2086
hc --batch "$(for o in $docked; do printf 'output remove %s ; ' "$o"; done)" >/dev/null
wait_for "exact again" "vdm_events | grep -q '^vdm.profile>>.*\"exact\"'" 5
sleep 1
check "both unplugged: one vdm.profile ($(profile_events))" test "$(profile_events)" -eq 1
events_stop
check_events_valid

hc plugin unload "$PLUGIN_SO" >/dev/null
wait_for "hl.monitor layout back" '[ "$(layout_of)" = "$initial_layout" ]' 5
check "unload restores the hl.monitor configuration" test "$(layout_of)" = "$initial_layout"
hc plugin load "$PLUGIN_SO" >/dev/null
wait_for "profile again" '[ "$(mon_field WAYLAND-3 .disabled)" = true ]' 5
extra_config ''
reload_config
wait_for "no declarations" '[ "$(layout_of)" = "$initial_layout" ]' 5
check "without declarations the plugin installs no monitor rule" test "$(layout_of)" = "$initial_layout"
wait_for "rules of three slots" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * 3)) ]'

# vdprofile identify → pasted into the configuration → the profile is selected.
lines=$(hc vdprofile identify)
info "identify: $(tr '\n' ' ' <<<"$lines")"
check "identify prints one vdm.output line per display" test "$(grep -c '^vdm.output(' <<<"$lines")" -eq 3
names=$(grep -o '^vdm.output("[^"]*"' <<<"$lines" | cut -d'"' -f2 | sort | tr '\n' ' ')
entries=$(for n in $names; do printf '{ output = "%s" }, ' "$n"; done)
extra_config "$lines
vdm.profile(\"identified\", { outputs = { $entries } })"
reload_config
check "no configuration errors with the identify lines" test -z "$(config_errors)"
check "the identified profile is selected exactly" jqok '.profile.name == "identified" and .profile.kind == "exact"' <<<"$(hcj vdprofile)"
check "vdprofile text names the profile" grep -q '^profile: identified (exact' <<<"$(hc vdprofile)"
check "vdprofile JSON lists 3 recognised displays" jqok '[.outputs[] | select(.declaration != null)] | length == 3' <<<"$(hcj vdprofile)"
check "vdprofile lists the identified profile as applicable" jqok 'any(.profiles[]; .name == "identified" and .applicable)' <<<"$(hcj vdprofile)"
check "vdprofile nope → bad_argument" jqok '.code == "bad_argument"' <<<"$(hcj vdprofile nope)"
extra_config ''
reload_config

# Capturing a layout (v0.8): arranged by hand in the editing mode, captured, pasted, reloaded.
LAYOUT_OUTPUTS='vdm.output("one", { connector = "WAYLAND-1", mode = "1920x1080", scale = 1 })
vdm.output("two", { connector = "WAYLAND-2", mode = "1280x720", scale = 1 })
vdm.output("three", { connector = "WAYLAND-3", mode = "1920x1080", scale = 1.5 })'
LAYOUT_ROW='vdm.profile("row", { outputs = { { output = "one", position = "0x0" },
    { output = "two", position = "1920x0" }, { output = "three", position = "3200x0" } } })'
extra_config "$LAYOUT_OUTPUTS
$LAYOUT_ROW"
reload_config
wait_for "row selected" "hcj vdprofile | jq -e '.profile.name == \"row\" and .profile.kind == \"exact\"' >/dev/null" 5
check "vdprofile validates" schema_ok vdprofile <<<"$(hcj vdprofile)"
check "vdprofile identify validates" schema_ok vdprofile identify <<<"$(hcj vdprofile identify)"
check "layout cancel without editing → not_applicable" jqok '.code == "not_applicable"' <<<"$(hcj vdctl layout cancel)"
events_start
check "vdctl layout edit answers ok" jqok '.ok == true' <<<"$(hcj vdctl layout edit)"
expect_vdm_event "vdm.profile reports the editing" profile '.name == "row" and .editing == true'
check "vdprofile.editing is true" jqok '.editing == true' <<<"$(hcj vdprofile)"
check "vdprofile text says the layout is arranged by hand" grep -q '^layout: arranged by hand' <<<"$(hc vdprofile)"
check "vdctl profile while editing → not_applicable" jqok '.code == "not_applicable"' <<<"$(hcj vdctl profile row)"
log_mark
# By hand: three (1280 wide at scale 1.5) leftmost, then one, then two.
hc eval 'hl.monitor({ output = "WAYLAND-3", mode = "1920x1080", position = "0x0", scale = 1.5 })' >/dev/null
hc eval 'hl.monitor({ output = "WAYLAND-1", mode = "1920x1080", position = "1280x0", scale = 1 })' >/dev/null
wl=$(hcj instances | jq -r --arg s "$HYPRLAND_INSTANCE_SIGNATURE" '.[] | select(.instance == $s) | .wl_socket')
if command -v wlr-randr >/dev/null; then
    WAYLAND_DISPLAY=$wl wlr-randr --output WAYLAND-2 --pos 3200,0 >/dev/null 2>&1
    info "WAYLAND-2 moved with wlr-randr (output management)"
else
    hc eval 'hl.monitor({ output = "WAYLAND-2", mode = "1280x720", position = "3200x0", scale = 1 })' >/dev/null
    info "wlr-randr not installed: WAYLAND-2 moved with hl.monitor"
fi
wait_for "arranged by hand" '[ "$(mon_field WAYLAND-2 .x)" = 3200 ] && [ "$(mon_field WAYLAND-3 .x)" = 0 ] && [ "$(mon_field WAYLAND-1 .x)" = 1280 ]' 5
sleep 1
check "no override warning while editing" test -z "$(log_since_mark | grep 'overrides the plugin')"
captured=$(hc vdprofile capture row)
info "capture: $(tr '\n' ' ' <<<"$captured")"
check "vdprofile capture validates" schema_ok vdprofile capture <<<"$(hcj vdprofile capture row)"
check "the capture replaces row" grep -qx -- '-- replaces profile "row"' <<<"$captured"
check "slots from left to right: three, one, two" \
    test "$(grep -o 'output = "[a-z]*"' <<<"$captured" | cut -d'"' -f2 | tr '\n' ' ')" = "three one two "
check "positions as arranged" grep -q '{ output = "three", position = "0x0" }' <<<"$captured"
check "a capture under another name warns about row" \
    jqok 'any(.warnings[]; test("profile \"row\" matches these displays exactly"))' <<<"$(hcj vdprofile capture desk)"
check "capture without a name → bad_argument" jqok '.code == "bad_argument"' <<<"$(hcj vdprofile capture)"
check "vdm.capture runs" test -z "$(vdm 'capture("row")' | grep -i error)"
monitor_rules_settle
log_mark
extra_config "$LAYOUT_OUTPUTS
$captured"
reload_config
expect_vdm_event "the reload ends the editing" profile '.editing == false'
events_stop
check "no configuration errors with the captured profile" test -z "$(config_errors)"
prof=$(hcj vdprofile)
check "the captured profile is selected exactly, editing over" jqok '.profile.name == "row" and .profile.kind == "exact" and .editing == false' <<<"$prof"
check "slots follow the captured order" \
    jqok '[.outputs[] | {(.connector): .slot}] | add == {"WAYLAND-3": 0, "WAYLAND-1": 1, "WAYLAND-2": 2}' <<<"$prof"
check "the outputs stay where they were arranged" \
    test "$(mon_field WAYLAND-3 '"\(.x)"') $(mon_field WAYLAND-1 '"\(.x)"') $(mon_field WAYLAND-2 '"\(.x)"')" = "0 1280 3200"
check "the pasted profile causes no modeset" \
    test "$(tail -n "+$((LOG_MARK + 1))" "$LOG_CAPTURE" | grep -c 'Applying monitor rule for')" -eq 0
# Cancel: the outputs go back to the profile.
hc vdctl layout edit >/dev/null
hc eval 'hl.monitor({ output = "WAYLAND-2", mode = "1280x720", position = "0x2000", scale = 1 })' >/dev/null
wait_for "WAYLAND-2 moved away" '[ "$(mon_field WAYLAND-2 .y)" = 2000 ]' 5
check "vdctl layout cancel answers ok" jqok '.ok == true' <<<"$(vdctl_json '{"op":"layout","action":"cancel"}')"
wait_for "WAYLAND-2 back" '[ "$(mon_field WAYLAND-2 .x)" = 3200 ] && [ "$(mon_field WAYLAND-2 .y)" = 0 ]' 5
check "cancel puts the outputs back to the profile" test "$(mon_field WAYLAND-2 '"\(.x),\(.y)"')" = "3200,0"
check "editing over after cancel" jqok '.editing == false' <<<"$(hcj vdprofile)"
# A display connected while editing cancels it.
vdm 'layout("edit")' >/dev/null
check "vdm.layout(\"edit\") starts the editing" jqok '.editing == true' <<<"$(hcj vdprofile)"
log_mark
hc output create wayland >/dev/null
wait_for "editing cancelled" "hcj vdprofile | jq -e '.editing == false' >/dev/null" 5
check "connecting a display cancels the editing" wait_for "the cancel in the log" "log_since_mark | grep -q 'layout: editing cancelled'" 3
added=$(hcj monitors all | jq -r '.[].name' | grep -vE '^WAYLAND-[123]$' | head -1)
hc output remove "$added" >/dev/null
wait_for "back to 3" '[ "$(hcj monitors all | jq length)" -eq 3 ]' 5
check_events_valid
extra_config ''
reload_config

# kanshi (a wlr-output-management client) overrides monitor rules: the plugin warns.
# Last in the section: the override stays for the rest of the nested session.
if command -v kanshi >/dev/null; then
    kanshi_conf=$(mktemp -t vdm-kanshi.XXXXXX)
    printf 'profile {\n  output WAYLAND-1 position 0,100\n  output WAYLAND-2 position 1920,100\n  output WAYLAND-3 position 3200,100\n}\n' >"$kanshi_conf"
    wl=$(hcj instances | jq -r --arg s "$HYPRLAND_INSTANCE_SIGNATURE" '.[] | select(.instance == $s) | .wl_socket')
    log_mark
    # kanshi keeps running, as in a real session, and re-applies its layout after the plugin.
    WAYLAND_DISPLAY=$wl timeout 5 kanshi -c "$kanshi_conf" >/dev/null 2>&1 &
    kanshi_pid=$!
    sleep 1
    extra_config 'vdm.output("one", { connector = "WAYLAND-1" })'
    reload_config
    wait_for "override warning" "log_since_mark | grep -q 'output-management client (kanshi?) overrides'" 4
    check "kanshi's override is reported" grep -q 'output-management client (kanshi?) overrides' <<<"$(log_since_mark)"
    wait "$kanshi_pid" 2>/dev/null
    rm -f "$kanshi_conf"
    extra_config ''
    reload_config
else
    info "kanshi not installed: override detection not tested"
fi

section "session file"
check "the session is written under XDG_STATE_HOME" wait_for "the session file" '[ -s "$SESSION_FILE" ]'
session=$(cat "$SESSION_FILE" 2>/dev/null)
status=$(hcj vdstatus)
check "the session names this instance" jqok --arg s "$HYPRLAND_INSTANCE_SIGNATURE" '.format == 1 and .instance == $s' <<<"$session"
check "the session holds the desktops and groups" \
    jqok --argjson st "$status" '.desktops.count == $st.count and ([.groups[] | {name, active}] == [$st.groups[] | {name, active}])' <<<"$session"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    check "the session holds a place for every managed window ($(jq '.places | length' <<<"$session"))" \
        test "$(jq '.places | length' <<<"$session")" -eq "$(hcj clients | jq '[.[] | select(.workspace.id > 0)] | length')"
fi
hc vdctl rename 2 Sess >/dev/null
check "a rename is written within a second or two" wait_for "the rename in the session" 'jq -e ".desktops.names[\"2\"] == \"Sess\"" "$SESSION_FILE" >/dev/null' 5

section "unload"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    # Unload with application rules installed and an exec rule still waiting for its window.
    extra_config 'vdm.app_rule({ match = { class = "vdmtest6" }, desktop = 3, slot = 1 })'
    reload_config
    check "an application rule is installed before the unload" jqok '.rules[0].workspace == 103' <<<"$(hcj vdrules)"
    vdm 'exec("sleep 30", { desktop = 2, slot = 0 })' >/dev/null
fi
events_start
hc plugin unload "$PLUGIN_SO" >/dev/null
expect_event "vdm.unloading before the unload" '^vdm\.unloading>>\{'
events_stop
sleep 0.5
check "compositor alive after unload" alive
check "plugin unloaded" not plugin_loaded
check "commands unregistered" grep -qi "unknown" <<<"$(hc vdstatus)"
check "plugin rules released" test "$(plugin_rule_count)" -eq 0
check_user_rules_untouched
check "plugin .so unmapped" not grep -qF "$PLUGIN_SO" "/proc/$(compositor_pid)/maps"
survivors=$(hcj workspaces | jq -c '[.[] | select(.id > 0) | .id] | sort')
info "workspaces left: $survivors"
if [ "$TEST_RULES" -eq 0 ] && [ "$TEST_WINDOWS" -eq 0 ]; then
    check "only the visible workspaces survive" test "$(jq length <<<"$survivors")" -eq ${#MONITOR_NAMES[@]}
fi
check_windows
if [ "$TEST_WINDOWS" -eq 1 ]; then
    hc dispatch 'hl.dsp.focus({ workspace = "1" })' >/dev/null
    open_class vdmtest6
    W6=$(win_by_class vdmtest6)
    check "after the unload the application rule is gone (workspace $(win_ws "$W6"), not 103)" \
        test "$(win_ws "$W6")" != 103
    close_class vdmtest6
    check "compositor alive after windows open and close without the plugin" alive
fi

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

section "removing a middle output"
# WAYLAND-2 (slot 1) goes away: WAYLAND-3 moves up to slot 1 and takes lane 1, lane 2 retires.
extra_config ''
hc plugin load "$PLUGIN_SO" >/dev/null
wait_for "plugin rules" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * 3)) ]'
vdm 'switch(3)' >/dev/null
expect_shown "desktop 3 before the removal" "3,103,203"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    WM=$(hcj clients | jq -r '[.[] | select(.workspace.id == 102)][0].address')
    vdm "move_window(3, { window = \"$WM\", slot = 2 })" >/dev/null
    expect_win_ws "a window on lane 2 (WAYLAND-3)" "$WM" 203
fi
hc output remove WAYLAND-2 >/dev/null
wait_for "two monitors" '[ "$(hcj monitors | jq length)" -eq 2 ]'
wait_for "lane 2 released" '[ "$(plugin_rule_count)" -eq $((DESKTOPS * 2)) ]' 5
status=$(hcj vdstatus)
check "slots shift: WAYLAND-1 slot 0 lane 0, WAYLAND-3 slot 1 lane 1" \
    jqok '[.slots[] | [.slot, .connector, .lane]] == [[0, "WAYLAND-1", 0], [1, "WAYLAND-3", 1]]' <<<"$status"
check "rules for two lanes ($(plugin_rule_count))" test "$(plugin_rule_count)" -eq $((DESKTOPS * 2))
wait_for "WAYLAND-3 shows lane 1" "mon_json WAYLAND-3 | jq -e '.activeWorkspace.id == 103' >/dev/null" 3
check "WAYLAND-3 shows the group's desktop on its new lane (103)" jqok '.activeWorkspace.id == 103' <<<"$(mon_json WAYLAND-3)"
check "workspaces 101-105 now on WAYLAND-3" jqok \
    '[.[] | select(.id >= 101 and .id <= 105 and .monitor == "WAYLAND-3")] | length == 5' <<<"$(hcj workspaces)"
wait_for "lane 2 workspaces destroyed" "hcj workspaces | jq -e '[.[] | select(.id >= 201 and .id <= 205 and .windows == 0)] | length == 0' >/dev/null" 3
if [ "$TEST_WINDOWS" -eq 1 ]; then
    # Merged into slot 0, then back on its display (restore): WAYLAND-3 now has lane 1.
    expect_win_ws "the window of the retired lane stays on its display, same desktop" "$WM" 103
fi
vdm 'switch(1)' >/dev/null
expect_shown "switching still moves both slots" "1,101"
check "compositor alive" alive
hc plugin unload "$PLUGIN_SO" >/dev/null

section "sessions"
# What the session gives back: after a plugin reload, then after a restart of Hyprland.
session_state() { hcj vdstatus | jq -c '{count, names: [.desktops[] | .name], groups: [.groups[] | {name, active, previous}]}'; }
extra_config 'vdm.desktops({ min = 2, max = 7, names = { "Main", "Web" } }); vdm.scratchpad("term")'
hc plugin load "$PLUGIN_SO" >/dev/null
wait_for "plugin loaded" plugin_loaded
reload_config
hc vdctl create Notes >/dev/null
hc vdctl rename 3 Mail >/dev/null
vdm 'switch(4)' >/dev/null
vdm 'switch(2)' >/dev/null
if [ "$TEST_WINDOWS" -eq 1 ]; then
    # Places: two windows of one class told apart by their initial title, one of another class.
    open_titled() { # open_titled <class> <title>
        hc eval "hl.exec_cmd(\"kitty $KITTY_NOCONFIRM --class $1 --title $2\")" >/dev/null
        wait_for "window $1 $2" "[ -n \"\$(win_titled $1 $2)\" ]" 10
    }
    win_titled() { hcj clients | jq -r --arg c "$1" --arg t "$2" '[.[] | select(.class == $c and .initialTitle == $t)] | last | .address // empty'; }
    open_titled vdmplace alpha
    vdm "move_window(3, { window = \"$(win_titled vdmplace alpha)\", slot = 1 })" >/dev/null
    open_titled vdmplace beta
    vdm "move_window(4, { window = \"$(win_titled vdmplace beta)\", slot = 0 })" >/dev/null
    open_titled vdmother one
    vdm "move_window(5, { window = \"$(win_titled vdmother one)\", slot = 1 })" >/dev/null
    expect_win_ws "alpha on desktop 3, slot 1" "$(win_titled vdmplace alpha)" 103
    expect_win_ws "beta on desktop 4, slot 0" "$(win_titled vdmplace beta)" 4
    vdm 'switch(2)' >/dev/null
    # A sticky window on desktop 2.
    open_titled vdmplace sticky
    hc vdctl sticky on window="$(win_titled vdmplace sticky)" >/dev/null
    # A window in desktop 2's scratchpad.
    open_titled vdmplace scratch
    vdm "move_to_scratchpad(\"term\", \"$(win_titled vdmplace scratch)\")" >/dev/null
    wait_for "in the scratchpad" '[ "$(win_json "$(win_titled vdmplace scratch)" | jq -r .workspace.name)" = special:vdm-2-term ]'
fi
before=$(session_state)
info "before: $before"
check "the state to keep (6 desktops, Mail, Notes, desktop 2 after 4)" \
    jqok '.count == 6 and .names[2] == "Mail" and .names[5] == "Notes" and .groups[0].active == 2 and .groups[0].previous == 4' <<<"$before"
check "the session is written" wait_for "names in the session" 'jq -e ".desktops.names[\"3\"] == \"Mail\" and .groups[0].previous == 4" "$SESSION_FILE" >/dev/null' 5

hc plugin unload "$PLUGIN_SO" >/dev/null
events_start
hc plugin load "$PLUGIN_SO" >/dev/null
wait_for "plugin loaded again" plugin_loaded
check "after a plugin reload the desktops are the same" wait_for "the same state" '[ "$(session_state)" = "$before" ]'
expect_vdm_event "vdm.session after a plugin reload" session '.restored == "reload"'
events_stop

hc eval 'hl.dispatch(hl.dsp.exit())' >/dev/null 2>&1
wait "$HYPR_PID" 2>/dev/null
check "the session is written when Hyprland exits" jqok '.groups[0].active == 2' <"$SESSION_FILE"
start_nested
info "restarted: $HYPRLAND_INSTANCE_SIGNATURE"
[ "$AUTOLOAD" -eq 1 ] || hc plugin load "$PLUGIN_SO" >/dev/null
wait_for "plugin loaded after the restart" plugin_loaded 10
check "after a restart the desktops, names and groups are back" wait_for "the same state" '[ "$(session_state)" = "$before" ]' 10
info "after: $(session_state)"
expect_shown "every slot shows desktop 2" "2,102,202"
vds=$(hcj vdsession)
check "vdsession validates" schema_ok vdsession <<<"$vds"
check "vdsession: restored after a restart, the file it uses" \
    jqok --arg f "$SESSION_FILE" '.session.restored == "restart" and .session.file == $f and .session.writable' <<<"$vds"
# Right after a restart the places may still be settling: compare two readings taken together.
check "vdstatus.session validates and counts the places" wait_for "vdstatus counts the places" \
    '[ "$(hcj vdsession | jq ".session.pending | length")" = "$(hcj vdstatus | jq ".session.pending")" ]' 5
schema_ok vdstatus <<<"$(hcj vdstatus)" || fail "vdstatus does not validate"
check "vdsession text form names the file" grep -q "session: $SESSION_FILE" <<<"$(hc vdsession)"
if [ "$TEST_WINDOWS" -eq 1 ]; then
    check "the places wait in the session" wait_for "pending places" \
        "jq -e '[.pending[] | select(.class == \"vdmplace\" or .class == \"vdmother\")] | length == 5' \"\$SESSION_FILE\" >/dev/null" 5
    check "the scratchpad's place keeps its name" \
        jqok '.pending[] | select(.initial_title == "scratch") | .scratchpad == "term" and .desktop == 2' <"$SESSION_FILE"
    check "the sticky window's place says so" \
        jqok '.pending[] | select(.initial_title == "sticky") | .sticky == true' <"$SESSION_FILE"
    check "vdsession: alpha would go to workspace 203" \
        jqok '.session.pending[] | select(.class == "vdmplace" and .title == "alpha") | .workspace == 203' <<<"$(hcj vdsession)"
    # Opened again in another order: each takes its own place, by initial title. A place
    # is a display: WAYLAND-3, slot 1 before the restart, is slot 2 (lane 2) now.
    events_start
    open_titled vdmplace beta
    open_titled vdmother one
    open_titled vdmplace alpha
    expect_win_ws "beta back on desktop 4, slot 0" "$(win_titled vdmplace beta)" 4
    expect_win_ws "alpha back on desktop 3 on its display (WAYLAND-3)" "$(win_titled vdmplace alpha)" 203
    expect_win_ws "the other class back on desktop 5 on WAYLAND-3" "$(win_titled vdmother one)" 205
    open_titled vdmplace scratch
    check "the scratchpad's window back in desktop 2's scratchpad, closed" wait_for "back in the scratchpad" \
        '[ "$(win_json "$(win_titled vdmplace scratch)" | jq -r .workspace.name)" = special:vdm-2-term ] && [ -z "$(hcj monitors | jq -r ".[].specialWorkspace.name" | tr -d "\n")" ]' 5
    open_titled vdmplace sticky
    expect_vdm_event "the sticky window is sticky again, cause session" sticky \
        ".address == \"$(win_titled vdmplace sticky)\" and .sticky and .cause == \"session\""
    vdm 'switch(1)' >/dev/null
    check "the restored sticky window follows a switch" wait_for "sticky follows" \
        '[ "$(( $(win_ws "$(win_titled vdmplace sticky)") % 100 ))" = 1 ]' 3
    vdm 'switch(2)' >/dev/null
    open_titled vdmplace gamma
    gamma_ws=$(win_ws "$(win_titled vdmplace gamma)")
    check "a window with no place left opens as today, on a desktop shown ($gamma_ws)" \
        grep -qxE "2|102|202" <<<"$gamma_ws"
    check "every place is taken" wait_for "no pending vdmplace" \
        "jq -e '[.pending[] | select(.class == \"vdmplace\" or .class == \"vdmother\")] | length == 0' \"\$SESSION_FILE\" >/dev/null" 5
    expect_vdm_event "vdm.session when a place is taken" session '.restored == null'
    check_events_valid
    events_stop
fi
check "the session now names the new instance" \
    wait_for "the new instance in the session" "jq -e --arg s \"\$HYPRLAND_INSTANCE_SIGNATURE\" '.instance == \$s' \"\$SESSION_FILE\" >/dev/null" 5
# vdctl session: save writes now, forget drops the places still waiting.
saved=$(jq .saved_at "$SESSION_FILE")
sleep 0.1
out=$(vdctl_json '{"op":"session","action":"save"}')
check "vdctl session save answers ok ($out)" answer_ok "$out"
check "session save writes the file now" jqok --argjson t "$saved" '.saved_at > $t' <"$SESSION_FILE"
check "vdctl session forget answers ok" test "$(hc vdctl session forget)" = ok
check "after forget no place waits in the file" jqok '.pending == []' <"$SESSION_FILE"
check "after forget vdstatus counts no place" jqok '.session.pending == 0' <<<"$(hcj vdstatus)"
check "vdm.session(\"save\") from Lua" test "$(vdm 'session("save")')" = "ok "
check "a wrong action is refused" jqok '.code == "bad_argument"' <<<"$(hcj vdctl session drop)"
# persist = false: no file is used, the interface says so.
extra_config 'vdm.desktops({ min = 2, max = 7, names = { "Main", "Web" } }); vdm.defaults({ persist = false })'
reload_config
check "persist = false: vdstatus.session is null" jqok '.session == null' <<<"$(hcj vdstatus)"
vds=$(hcj vdsession)
check "persist = false: vdsession is null and validates" \
    eval 'jqok ".session == null" <<<"$vds" && schema_ok vdsession <<<"$vds"'
check "persist = false: session save is not_applicable" \
    jqok '.code == "not_applicable"' <<<"$(vdctl_json '{"op":"session","action":"save"}')"
check "compositor alive" alive
hc plugin unload "$PLUGIN_SO" >/dev/null

# ── summary ───────────────────────────────────────────────────────────────────
printf '\n%s%d passed, %d failed%s\n' "$B" "$PASSES" "$FAILURES" "$N"
if [ "$KEEP" -eq 1 ]; then
    echo "Nested instance kept: export HYPRLAND_INSTANCE_SIGNATURE=$HYPRLAND_INSTANCE_SIGNATURE (pid $HYPR_PID)"
fi
exit "$FAILURES"
