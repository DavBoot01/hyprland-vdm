#!/usr/bin/env bash
# Inside the vdm-hyprpm image, under headless.sh: installs the plugin from /src with hyprpm as a
# user would (update, add, enable, reload) in a Hyprland whose configuration has a guarded vdm
# section, and checks that the plugin is loaded and the section applied. Tests the commit checked
# out in /src (hyprpm clones it), not uncommitted changes.
set -uo pipefail
failed=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failed=1; fi; }

git clone -q /src /tmp/vdm && git -C /tmp/vdm checkout -q "$(git -C /src rev-parse HEAD)"
export XDG_STATE_HOME=$(mktemp -d)
mkdir -p ~/.config/hypr
cat > ~/.config/hypr/hyprland.lua <<'LUA'
-- The README's hyprpm and quick start sections.
hl.monitor({ output = "", mode = "preferred", position = "auto", scale = 1 })
hl.permission("/usr/(bin|local/bin)/hyprpm", "plugin", "allow")
hl.on("hyprland.start", function() hl.exec_cmd("hyprpm reload") end)

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    vdm.desktops({ count = 5, names = { "Main", "Web", "Code", "Chat", "Media" } })

    for i = 1, 5 do
        hl.bind("SUPER + " .. i,         function() vdm.switch(i) end)
        hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end)
    end
    hl.bind("SUPER + CTRL + right", function() vdm.switch("next") end)
    hl.bind("SUPER + CTRL + left",  function() vdm.switch("prev") end)

    -- Thunderbird always opens on desktop 4.
    vdm.app_rule({ match = { class = "thunderbird" }, desktop = 4 })
end
LUA
start() {
    unset HYPRLAND_INSTANCE_SIGNATURE
    local before
    before=$(ls -1 "$XDG_RUNTIME_DIR/hypr" 2>/dev/null)
    start-hyprland >>/tmp/hyprland.out 2>&1 &
    for _ in $(seq 50); do
        sleep 0.2
        for s in $(ls -1 "$XDG_RUNTIME_DIR/hypr" 2>/dev/null); do
            echo "$before" | grep -qx "$s" || { [ -S "$XDG_RUNTIME_DIR/hypr/$s/.socket.sock" ] && export HYPRLAND_INSTANCE_SIGNATURE=$s; }
        done
        [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ] && return 0
    done
    echo "Hyprland did not start"; cat /tmp/hyprland.out; exit 2
}
start
hyprctl version | head -1

hyprpm update >/tmp/update.log 2>&1;          check "hyprpm update (headers)" "grep -q 'installed headers' /tmp/update.log"
hyprpm add /tmp/vdm </dev/null >/tmp/add.log 2>&1; check "hyprpm add builds the plugin" "grep -q 'built hyprland-vdm into build/libhyprland-vdm.so' /tmp/add.log"
hyprpm enable hyprland-vdm >/tmp/enable.log 2>&1; check "hyprpm enable loads it" "grep -q 'Loaded hyprland-vdm' /tmp/enable.log"
hyprpm reload >/tmp/reload.log 2>&1;          check "hyprpm reload" "grep -q 'load state ensured' /tmp/reload.log"
sleep 1
check "plugin loaded" "hyprctl plugin list | grep -q 'Plugin hyprland-vdm'"
applied() {
    check "$1: guarded section applied" "hyprctl -j vdstatus | jq -e '(.desktops | length) == 5 and .desktops[1].name == \"Web\"' >/dev/null"
    check "$1: app rule installed" "hyprctl -j vdrules | jq -e '.rules | length == 1' >/dev/null"
    check "$1: no configuration errors" "[ -z \"\$(hyprctl configerrors | grep -v '^$')\" ]"
}
applied "enabled"

# A new session: hyprpm reload from hyprland.start loads the plugin.
first=$HYPRLAND_INSTANCE_SIGNATURE
hyprctl dispatch 'hl.dsp.exit()' >/dev/null 2>&1
for _ in $(seq 50); do pgrep -x Hyprland >/dev/null || break; sleep 0.2; done
start
for _ in $(seq 30); do hyprctl plugin list | grep -q 'Plugin hyprland-vdm' && break; sleep 0.5; done
check "restart: a new instance" "[ \"$HYPRLAND_INSTANCE_SIGNATURE\" != \"$first\" ] && [ \"$(pgrep -cx Hyprland)\" = 1 ]"
check "restart: loaded at startup" "hyprctl plugin list | grep -q 'Plugin hyprland-vdm'"
sleep 1
applied "restart"
if [ $failed != 0 ]; then
    for f in update add enable reload; do echo "--- $f"; sed 's/\x1b\[[0-9;]*[A-Za-z]//g' /tmp/$f.log | tail -15; done
fi
exit $failed
