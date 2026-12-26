-- hyprland-vdm: the configuration the demos are recorded with.
--
-- It takes the place of the vdm part of a Hyprland configuration while recording (dbg/demo/config.sh on),
-- so that nothing personal reaches the screen: the outputs are matched by connector, never by make,
-- model or serial, and the profiles have neutral names. Edit the three connectors to your monitors.
-- The wallpapers come from dbg/demo/wallpapers.sh.

hl.plugin.load(os.getenv("HOME") .. "/.config/hypr/plugins/libhyprland-vdm.so")
if not hl.plugin.vdm then
    return
end
local vdm = hl.plugin.vdm

local walls = os.getenv("HOME") .. "/.local/share/vdm-demo/wallpapers/"

vdm.defaults({
    extra = { action = "extend", placement = "right" },
    notify_via = "events",
})

vdm.desktops({
    count = 5,
    names = { "Main", "Web", "Code", "Chat", "Media" },
    wallpaper = walls .. "1.png",
})
vdm.desktop(2, { wallpaper = walls .. "2.png" })
vdm.desktop(3, { wallpaper = walls .. "3.png", layout = "master", layout_opts = { orientation = "left" } })
vdm.desktop(4, { wallpaper = walls .. "4.png" })
vdm.desktop(5, { wallpaper = walls .. "5.png", layout = "monocle" })

-- ── Outputs, by connector ──────────────────────────────────────────────
vdm.output("laptop", { connector = "eDP-1", lid = true })
vdm.output("left",   { connector = "DP-6" })
vdm.output("right",  { connector = "DP-5" })

-- ── Profiles ───────────────────────────────────────────────────────────
-- With the lid closed the laptop's panel leaves "desk", which goes on with the two monitors.
vdm.profile("desk", { outputs = {
    { output = "left",   position = "0x0" },
    { output = "right",  position = "2560x0" },
    { output = "laptop", position = "5120x0" },
} })

vdm.profile("single", { outputs = {
    { output = "left",   position = "0x0" },
    { output = "laptop", position = "2560x0" },
} })

vdm.profile("laptop", { outputs = {
    { output = "laptop", position = "0x0" },
} })

-- ── Keys ───────────────────────────────────────────────────────────────
for i = 1, 5 do
    hl.bind("SUPER + " .. i, function() vdm.switch(i) end)
    hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end)
end
hl.bind("SUPER + ALT + right", function() vdm.switch("next") end)
hl.bind("SUPER + ALT + left",  function() vdm.switch("prev") end)
hl.bind("SUPER + mouse_down",  function() vdm.switch("next") end)
hl.bind("SUPER + mouse_up",    function() vdm.switch("prev") end)
hl.bind("SUPER + grave",       function() vdm.switch("last") end)

-- A prompt that says nothing of the user or the machine.
vdm.scratchpad("term", { exec = "kitty --class vdm-term env PS1='$ ' bash --norc --noprofile" })
hl.bind("SUPER + S",         function() vdm.toggle_scratchpad("term") end)
hl.bind("SUPER + SHIFT + S", function() vdm.move_to_scratchpad("term") end)
hl.bind("SUPER + P",         function() vdm.toggle_sticky() end)

hl.window_rule({ match = { class = "vdm-term" }, float = true,
                 size = "monitor_w*0.6 monitor_h*0.5", center = true,
                 suppress_event = "maximize" })
-- The small floating window of scene 6 (fill.sh).
hl.window_rule({ match = { class = "vdm-demo-clock" }, float = true, size = "360 110",
                 move = "monitor_w-400 80",
                 suppress_event = "maximize" })
hl.animation({ leaf = "specialWorkspace", enabled = true, speed = 1.5,
               bezier = "default", style = "fade" })
