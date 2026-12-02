-- ┌────────────────────────────────────────────────────────────────────────┐
-- │ hyprland-vdm — configurazione per l'istanza Hyprland annidata di test  │
-- └────────────────────────────────────────────────────────────────────────┘
--
-- Usata da dbg/run_nested.sh e dbg/smoke_test.sh. Richiede Hyprland >= 0.57
-- (config Lua). Gli output dell'istanza annidata si chiamano WAYLAND-<n>:
-- WAYLAND-1 nasce con l'istanza, gli altri con `hyprctl output create wayland`.
--
-- Il comportamento si regola con variabili d'ambiente, lette a ogni reload:
--
--   VDM_PLUGIN=<path .so>   carica il plugin dalla config (hl.plugin.load),
--                           come farebbe un utente reale. Se manca, il plugin
--                           si carica a mano con `hyprctl plugin load`.
--   VDM_TEST_RULES=1        aggiunge workspace rule utente che si sovrappongono
--                           a quelle del plugin (stessi id, monitor diversi,
--                           nomi diversi) per verificare che il plugin non le
--                           modifichi e che i conflitti restino gestibili.
--   VDM_TEST_WINDOWS=1      all'avvio apre finestre kitty su workspace gestiti
--                           dal plugin (desktop 1 e 2, più monitor).
--   VDM_TEST_EXTRA=<file>   file Lua eseguito a ogni reload dentro la sezione del
--                           plugin, con `vdm` come argomento: lo smoke test lo
--                           riscrive per provare dichiarazioni diverse.
--
-- Il modificatore dei keybind è ALT: SUPER viene intercettato dalla sessione
-- host e non arriva all'istanza annidata.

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

-- Risoluzioni e scale diverse per esercitare il calcolo delle geometrie e
-- l'ordinamento dei monitor. Nel backend wayland annidato la modalità reale
-- dipende dalla finestra host: quello che conta qui sono nome, posizione e scala.
hl.monitor({ output = "WAYLAND-1", mode = "1920x1080", position = "0x0",    scale = 1 })
hl.monitor({ output = "WAYLAND-2", mode = "1280x720",  position = "1920x0", scale = 1 })
hl.monitor({ output = "WAYLAND-3", mode = "1920x1080", position = "3200x0", scale = 1.5 })
-- Catch-all per output in più (es. `run_nested.sh -m 4`).
hl.monitor({ output = "", mode = "preferred", position = "auto-right", scale = 1 })

----------------
---- PLUGIN ----
----------------

if PLUGIN_SO then
    hl.plugin.load(PLUGIN_SO)
end

-- La sezione del plugin gira solo quando il plugin esiste (al primo parse non c'è).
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

-- Niente animazioni: i test leggono lo stato subito dopo i comandi e le
-- transizioni renderebbero i risultati dipendenti dai tempi.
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
        -- Un reload automatico a metà test cambierebbe lo stato sotto i piedi.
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

-- Workspace speciale: non è numerato e il plugin deve ignorarlo.
hl.workspace_rule({ workspace = "special:scratch", gaps_out = 40 })

if TEST_RULES then
    -- Copia della rule reale dell'utente (~/.config/hypr/workspaces.lua):
    -- copre gli stessi id dei desktop sul primo monitor (1-5).
    hl.workspace_rule({ workspace = "r[1-10]", persistent = true })

    -- Stesso id di una rule del plugin ma monitor diverso: il plugin vuole il
    -- workspace 3 su WAYLAND-1, l'utente lo chiede su WAYLAND-2.
    hl.workspace_rule({ workspace = "3", monitor = "WAYLAND-2" })

    -- Nome di default in conflitto con quello generato dal plugin (vd2:WAYLAND-2).
    hl.workspace_rule({ workspace = "102", default_name = "user-102" })

    -- Rule per nome: non deve interferire con le rule numeriche del plugin.
    hl.workspace_rule({ workspace = "name:mail", monitor = "WAYLAND-3", persistent = true })
end

----------------
---- EVENTS ----
----------------

local function notify(text, color)
    hl.notification.create({ text = text, timeout = 3000, color = color or "rgba(33ccffff)" })
end

hl.on("config.reloaded", function()
    notify("[vdm-test] config ricaricata")
end)

hl.on("hyprland.start", function()
    if TEST_WINDOWS then
        -- Finestre su workspace che il plugin crea/gestisce: tengono vivo il
        -- workspace anche senza persistenza e verificano che lo spostamento sul
        -- monitor giusto porti con sé i client.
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

-- Workspace dei desktop virtuali del primo monitor (id 1-5).
for i = 1, 5 do
    hl.bind(mod .. " + " .. i,             hl.dsp.focus({ workspace = i }))
    hl.bind(mod .. " + SHIFT + " .. i,     hl.dsp.window.move({ workspace = i }))
end

hl.bind(mod .. " + S",         hl.dsp.workspace.toggle_special("scratch"))
hl.bind(mod .. " + SHIFT + S", hl.dsp.window.move({ workspace = "special:scratch" }))

-- Ispezione rapida dello stato del plugin, stampato come notifica.
local function showCommand(cmd)
    return hl.dsp.exec_cmd("hyprctl notify 1 6000 0 \"$(hyprctl " .. cmd .. " 2>&1 | head -c 400)\"")
end
hl.bind(mod .. " + I", showCommand("vdprofile"))
hl.bind(mod .. " + L", showCommand("vdstatus"))

-- Load/unload del plugin senza uscire dall'istanza.
if PLUGIN_SO then
    hl.bind(mod .. " + P",         hl.dsp.exec_cmd("hyprctl plugin load " .. PLUGIN_SO))
    hl.bind(mod .. " + SHIFT + P", hl.dsp.exec_cmd("hyprctl plugin unload " .. PLUGIN_SO))
end
