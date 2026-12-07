-- ┌────────────────────────────────────────────────────────────────────────┐
-- │ hyprland-vdm — configuration of the nested Hyprland test instance      │
-- └────────────────────────────────────────────────────────────────────────┘
--
-- Used by dbg/run_nested.sh and dbg/smoke_test.sh (see docs/testing.md). Needs
-- Hyprland 0.57 or later (Lua configuration). The nested instance's outputs are
-- WAYLAND-<n>: WAYLAND-1 comes with the instance, the others with
-- `hyprctl output create wayland`.
--
-- Environment variables, read at every reload, change what it does:
--
--   VDM_PLUGIN=<.so path>   load the plugin from the configuration
--                           (hl.plugin.load), as a user would. Without it, load
--                           the plugin by hand with `hyprctl plugin load`.
--   VDM_TEST_RULES=1        add user workspace rules that overlap the plugin's
--                           (same ids, other monitors, other names), to check
--                           that the plugin leaves them alone and that the
--                           conflicts stay manageable.
--   VDM_TEST_WINDOWS=1      open kitty windows on workspaces the plugin manages
--                           at startup (desktops 1 and 2, several monitors).
--   VDM_TEST_EXTRA=<file>   a Lua file run at every reload inside the plugin
--                           section, with `vdm` as its argument: the smoke test
--                           rewrites it to try different declarations.
--
-- Keybinds use ALT: the host session takes SUPER before the nested instance
-- sees it.

local function env(name, fallback)
    local value = os.getenv(name)
    if value == nil or value == "" then
        return fallback
    end
    return value
end

local function flag(name)
    local value = env(name, "0")
    return value == "1" or value == "true" or value == "yes"
end

local PLUGIN_SO     = env("VDM_PLUGIN", nil)
local TEST_RULES    = flag("VDM_TEST_RULES")
local TEST_WINDOWS  = flag("VDM_TEST_WINDOWS")
local terminal      = "kitty"
local mod           = "ALT"

------------------
---- MONITORS ----
------------------

-- Different sizes and scales, to exercise the geometry and the monitor order.
-- In the nested Wayland backend the real mode depends on the host window: what
-- matters here are the name, the position and the scale.
hl.monitor({ output = "WAYLAND-1", mode = "1920x1080", position = "0x0",    scale = 1 })
hl.monitor({ output = "WAYLAND-2", mode = "1280x720",  position = "1920x0", scale = 1 })
hl.monitor({ output = "WAYLAND-3", mode = "1920x1080", position = "3200x0", scale = 1.5 })
-- Catch-all for more outputs (e.g. `run_nested.sh -m 4`).
hl.monitor({ output = "", mode = "preferred", position = "auto-right", scale = 1 })

----------------
---- PLUGIN ----
----------------

if PLUGIN_SO then
    hl.plugin.load(PLUGIN_SO)
end

-- The plugin section runs only when the plugin exists (it does not on the first parse).
if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    local extra = env("VDM_TEST_EXTRA", nil)
    if extra then
        local chunk = loadfile(extra)
        if chunk then
            chunk(vdm)
        end
    end
end

-----------------------
---- LOOK AND FEEL ----
-----------------------

-- No animations: the tests read the state right after the commands, and
-- transitions would make the results depend on timing.
hl.config({
    general = {
        gaps_in     = 4,
        gaps_out    = 8,
        border_size = 3,
        col = {
            active_border   = "rgba(33ccffee)",
            inactive_border = "rgba(595959aa)",
        },
        layout = "dwindle",
    },

    decoration = {
        rounding = 6,
        shadow   = { enabled = false },
        blur     = { enabled = false },
    },

    animations = {
        enabled = false,
    },

    misc = {
        force_default_wallpaper = 0,
        disable_hyprland_logo   = true,
        disable_splash_rendering = true,
        -- An automatic reload in the middle of a test would change the state under it.
        disable_autoreload      = true,
    },

    input = {
        kb_layout    = "it",
        follow_mouse = 1,
    },

    debug = {
        disable_logs = false,
    },
})

-------------------------
---- WORKSPACE RULES ----
-------------------------

-- A special workspace: not numbered, the plugin must ignore it.
hl.workspace_rule({ workspace = "special:scratch", gaps_out = 40 })

if TEST_RULES then
    -- A rule as users write it: it covers the same ids as the desktops on
    -- the first monitor (1-5).
    hl.workspace_rule({ workspace = "r[1-10]", persistent = true })

    -- The same id as a plugin rule on another monitor: the plugin wants
    -- workspace 3 on WAYLAND-1, the user asks for it on WAYLAND-2.
    hl.workspace_rule({ workspace = "3", monitor = "WAYLAND-2" })

    -- A default name that conflicts with the one the plugin gives it.
    hl.workspace_rule({ workspace = "102", default_name = "user-102" })

    -- A rule by name: it must not interfere with the plugin's numeric rules.
    hl.workspace_rule({ workspace = "name:mail", monitor = "WAYLAND-3", persistent = true })
end

----------------
---- EVENTS ----
----------------

local function notify(text, color)
    hl.notification.create({ text = text, timeout = 3000, color = color or "rgba(33ccffff)" })
end

hl.on("config.reloaded", function()
    notify("[vdm-test] configuration reloaded")
end)

hl.on("hyprland.start", function()
    if TEST_WINDOWS then
        -- Windows on workspaces the plugin creates and manages: they keep the
        -- workspace alive without persistence, and check that moving it to the
        -- right monitor takes its clients along.
        hl.exec_cmd(terminal, { workspace = "1 silent" })
        hl.exec_cmd(terminal, { workspace = "2 silent" })
        hl.exec_cmd(terminal, { workspace = "102 silent" })
        hl.exec_cmd(terminal, { workspace = "special:scratch silent" })
    end
end)

---------------------
---- KEYBINDINGS ----
---------------------

hl.bind(mod .. " + Return", hl.dsp.exec_cmd(terminal))
hl.bind(mod .. " + Q",      hl.dsp.window.close())
hl.bind(mod .. " + F",      hl.dsp.window.fullscreen())
hl.bind(mod .. " + V",      hl.dsp.window.float({ action = "toggle" }))
hl.bind(mod .. " + R",      hl.dsp.reload_config())

-- Hyprland's own workspaces 1-5 (the desktops of the first monitor).
for i = 1, 5 do
    hl.bind(mod .. " + " .. i,             hl.dsp.focus({ workspace = i }))
    hl.bind(mod .. " + SHIFT + " .. i,     hl.dsp.window.move({ workspace = i }))
end

hl.bind(mod .. " + S",         hl.dsp.workspace.toggle_special("scratch"))
hl.bind(mod .. " + SHIFT + S", hl.dsp.window.move({ workspace = "special:scratch" }))

-- A quick look at the plugin's state, shown as a notification.
local function showCommand(cmd)
    return hl.dsp.exec_cmd("hyprctl notify 1 6000 0 \"$(hyprctl " .. cmd .. " 2>&1 | head -c 400)\"")
end
hl.bind(mod .. " + I", showCommand("vdprofile"))
hl.bind(mod .. " + L", showCommand("vdstatus"))

-- Load and unload the plugin without leaving the instance.
if PLUGIN_SO then
    hl.bind(mod .. " + P",         hl.dsp.exec_cmd("hyprctl plugin load " .. PLUGIN_SO))
    hl.bind(mod .. " + SHIFT + P", hl.dsp.exec_cmd("hyprctl plugin unload " .. PLUGIN_SO))
end
