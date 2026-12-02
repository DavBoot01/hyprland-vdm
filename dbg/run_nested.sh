#!/bin/bash
#
# Script Name: run_nested.sh
# Description: Launches a nested Hyprland instance for plugin testing.
#
# Author:      Davide Cardillo <cardillo.davide85@gmail.com>
# Owner:       No Company
# Created:     2025-12-28
# Version:     2.0.0
# License:     MIT
#
# Usage:       source ./run_nested.sh [options]   (bash or zsh)
#
# ==============================================================================
# REVISION HISTORY:
# Date        Author            Description
# 2025-12-28  Davide Cardillo   Initial creation and sourcing check
# 2025-12-29  Davide Cardillo   Multi-monitor nested Hyprland instances
# 2026-11-30  Davide Cardillo   Lua config (Hyprland 0.57), test scenarios,
#                               reliable instance detection
# ==============================================================================

function help_message {
    echo "Usage: source ./run_nested.sh [-m <monitors>] [-p] [-r] [-w] [-d] [-D] [-l] [-h]"
    echo "  -m <n> : number of monitors (default: 3)"
    echo "  -p     : load the plugin from the config (hl.plugin.load of build/libhyprland-vdm.so)"
    echo "  -r     : add user workspace rules that overlap the plugin ones (VDM_TEST_RULES)"
    echo "  -w     : open kitty windows on plugin workspaces at startup (VDM_TEST_WINDOWS)"
    echo "  -d     : close the nested instance started from this shell"
    echo "  -D     : close all nested instances"
    echo "  -l     : list nested instances"
    echo "  -h     : show this help"
}

# PIDs of every Hyprland process except the oldest one (the host session).
function nested_pids {
    local host
    host=$(pgrep -u "$USER" -o -x Hyprland)
    pgrep -u "$USER" -x Hyprland | command grep -vx "$host"
}

function close_current_instance {
    if [ -z "$HYPR_NESTED_PID" ]; then
        echo "No nested Hyprland instance started from this shell."
        return 0
    fi
    echo "Closing nested Hyprland instance with PID: $HYPR_NESTED_PID"
    kill "$HYPR_NESTED_PID" 2>/dev/null
    unset HYPR_NESTED_PID HYPRLAND_INSTANCE_SIGNATURE
}

# >> Detect script file (works in both bash and zsh)
if [ -n "$BASH_SOURCE" ]; then
    SCRIPT_FILE="${BASH_SOURCE[0]}"
elif [ -n "$ZSH_VERSION" ]; then
    SCRIPT_FILE="${(%):-%x}"
else
    SCRIPT_FILE="$0"
fi

# >> Check if the script is being sourced
if [[ "$SCRIPT_FILE" == "$0" ]] && [ -z "$ZSH_VERSION" ]; then
    echo "ERROR: This script must be sourced to export variables to your current shell."
    echo "Usage: source ./run_nested.sh"
    exit 1
fi

SCRIPT_DIR=$(dirname "$(realpath "$SCRIPT_FILE")")
PROJECT_DIR=$(dirname "$SCRIPT_DIR")
CONFIG_FILE="$SCRIPT_DIR/hyprland_test.lua"
PLUGIN_SO="$PROJECT_DIR/build/libhyprland-vdm.so"

# Note: WLR_WL_OUTPUTS doesn't work for Hyprland >= 0.52, extra outputs are
# created with `hyprctl output create wayland`.
MONITORS=3
AUTOLOAD=false
TEST_RULES=0
TEST_WINDOWS=0
ACTION=start

while [[ $# -gt 0 ]]; do
    case "$1" in
        -m) MONITORS="$2"; shift 2 ;;
        -p) AUTOLOAD=true; shift ;;
        -r) TEST_RULES=1; shift ;;
        -w) TEST_WINDOWS=1; shift ;;
        -d) ACTION=close; shift ;;
        -D) ACTION=close_all; shift ;;
        -l) ACTION=list; shift ;;
        -h) ACTION=help; shift ;;
        *)
            echo "Invalid option: $1"
            help_message
            return 1
            ;;
    esac
done

case "$ACTION" in
    close) close_current_instance; return 0 ;;
    close_all)
        echo "Closing all nested Hyprland instances..."
        nested_pids | xargs -r kill
        unset HYPR_NESTED_PID HYPRLAND_INSTANCE_SIGNATURE
        return 0
        ;;
    list) nested_pids; return 0 ;;
    help) help_message; return 0 ;;
esac

if [ "$AUTOLOAD" = true ] && [ ! -f "$PLUGIN_SO" ]; then
    echo "ERROR: $PLUGIN_SO not found, run 'just build' first."
    return 1
fi

# >> Remember the instances that exist before the launch
HYPR_RUNTIME="$XDG_RUNTIME_DIR/hypr"
PREVIOUS_SESSIONS=$(command ls -1 "$HYPR_RUNTIME" 2>/dev/null)

echo "Launching nested Hyprland instance ($CONFIG_FILE)..."
(
    export VDM_TEST_RULES=$TEST_RULES VDM_TEST_WINDOWS=$TEST_WINDOWS
    if [ "$AUTOLOAD" = true ]; then
        export VDM_PLUGIN="$PLUGIN_SO"
    else
        unset VDM_PLUGIN
    fi
    # The child must not talk to the host instance.
    unset HYPRLAND_INSTANCE_SIGNATURE
    exec start-hyprland -- --config "$CONFIG_FILE"
) >"$SCRIPT_DIR/hyprland_nested.log" 2>&1 &
HYPR_PID=$!

# >> Wait (max ~10s) for a new instance directory with a live socket
NEW_SIGNATURE=""
for _ in $(seq 1 50); do
    sleep 0.2
    for session in $(command ls -1 "$HYPR_RUNTIME" 2>/dev/null); do
        if ! printf '%s\n' "$PREVIOUS_SESSIONS" | command grep -qxF "$session" \
            && [ -S "$HYPR_RUNTIME/$session/.socket.sock" ]; then
            NEW_SIGNATURE=$session
            break
        fi
    done
    [ -n "$NEW_SIGNATURE" ] && break
done

if [ -z "$NEW_SIGNATURE" ]; then
    echo "Error: could not identify the new Hyprland instance (see $SCRIPT_DIR/hyprland_nested.log)."
    kill "$HYPR_PID" 2>/dev/null
    return 1
fi

export HYPRLAND_INSTANCE_SIGNATURE=$NEW_SIGNATURE
export HYPR_NESTED_PID=$HYPR_PID

# >> Extra monitors
if [ "$MONITORS" -gt 1 ]; then
    echo "Creating $((MONITORS - 1)) extra monitor(s)..."
    for ((i = 1; i < MONITORS; i++)); do
        hyprctl output create wayland >/dev/null
    done
fi

echo "-----------------------------------------------------"
echo "Nested instance started with PID: $HYPR_PID"
echo "HYPRLAND_INSTANCE_SIGNATURE exported: $HYPRLAND_INSTANCE_SIGNATURE"
echo "Scenario: monitors=$MONITORS autoload=$AUTOLOAD rules=$TEST_RULES windows=$TEST_WINDOWS"
echo "-----------------------------------------------------"
echo "hyprctl commands now target the nested instance."
echo "Keybinds (ALT): Return kitty, 1-5 workspace, I vdprofile, L vdstatus, R reload"
echo "Stop it with: source $SCRIPT_FILE -d"
echo "Logs: tail -f \$XDG_RUNTIME_DIR/hypr/\$HYPRLAND_INSTANCE_SIGNATURE/hyprland.log"
echo "-----------------------------------------------------"
