# Configuration

hyprland-vdm is configured in Hyprland's Lua configuration (`hyprland.lua`), through the functions it registers under `hl.plugin.vdm`. The configuration is the only source of truth: everything is rebuilt on every reload. How the options work together is explained in [design.md](design.md).

> **Status (v0.1).** Every field of `vdm.desktops` and `vdm.defaults` is checked. In v0.1 monitors are ordered by connector name and all of them form the group `main`; `binding` and every `vdm.defaults` field except `notify_via` take effect with monitor profiles in v0.2, `swipe` in v0.3. The sections below say when each part becomes available.

## Loading the plugin

```lua
hl.plugin.load("/usr/lib/hyprland-vdm/libhyprland-vdm.so")

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    -- vdm.desktops(...), vdm.output(...), vdm.profile(...), keybinds
end
```

The `if hl.plugin.vdm then` guard is required. Hyprland parses the configuration once before the plugin exists and reloads it right after loading it, so the plugin section must be skipped on the first pass. A plugin loaded by hand (`hyprctl plugin load`) also triggers a reload, so the section runs in both cases.

Invalid declarations raise a Lua error, shown in Hyprland's configuration error overlay with the function, the declaration and the field at fault. A configuration with errors leaves the previous valid state in place.

## Desktops

*Available from v0.1.*

`vdm.desktops(spec)`, at most once, only from the configuration file. Unknown fields and wrong types are errors:

| Field | Type | Default | Notes |
|---|---|---|---|
| `count` | integer | `5` | Number of desktops, `1 ≤ count < stride`. |
| `names` | array of strings | `{}` | Display names, unique; missing entries default to the desktop number. |
| `stride` | integer | `100` | Distance between lanes in the workspace id space. |
| `max_slots` | integer | `4` | Number of lanes reserved for slots. |
| `binding` | `"slot"` \| `"output"` | `"slot"` | Default workspace binding of outputs. |
| `wrap` | boolean | `true` | `next` and `prev` wrap around. |
| `sync_external` | boolean | `true` | Follow workspace changes made outside the plugin. |
| `name_template` | string | `"{name}:{target}"` | Workspace name; `{name}`, `{index}` and `{target}` are replaced. |
| `swipe` | table \| `false` | `false` | Swipe between desktops, see [Swipe](#swipe). |
| `notify` | boolean | `false` | Notification on every desktop change. |

Keybinds use the runtime functions listed in [ipc.md](ipc.md#lua-functions):

```lua
if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    vdm.desktops({ count = 5, names = { "Main", "Web", "Code", "Chat", "Media" } })

    for i = 1, 5 do
        hl.bind("SUPER + " .. i,         function() vdm.switch(i) end)
        hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end)
    end
    hl.bind("SUPER + CTRL + right", function() vdm.switch("next") end)
    hl.bind("SUPER + CTRL + left",  function() vdm.switch("prev") end)

    -- Open Thunderbird on desktop 4 of the first monitor.
    hl.window_rule({ match = { class = "thunderbird" }, workspace = tostring(vdm.workspace(4, 0)) })
end
```

The plugin owns the workspace ids `lane × stride + 1 … lane × stride + count` (1–5, 101–105, … with the defaults). Workspaces outside this range, named workspaces and special workspaces are never touched. A user workspace rule on a single id inside the range is overridden by the plugin, with a warning.

## Monitor profiles

*Available from v0.2.*

Profiles replace kanshi. **kanshi and other tools that change outputs through wlr-output-management must be turned off**: they override Hyprland's monitor rules.

Keep the plugin section after your `hl.monitor` rules: the plugin's monitor rules are installed while the configuration is parsed, so that Hyprland applies them right after the parse without a second modeset, and an `hl.monitor` rule for the same output written after them would win. Declare `vdm.desktops` and the outputs before the profiles that use them: every declaration is checked when it is made, so that errors show up in Hyprland's configuration error overlay, and the order of the outputs is kept.

### `vdm.output(name, spec)`

Declares a display and its default settings.

| Field | Type | Default | Notes |
|---|---|---|---|
| `make`, `model`, `serial` | string | — | EDID selector, any combination; compared exactly. |
| `connector` | string | — | Connector selector, e.g. `"eDP-1"`. Only for outputs that never change port, such as a laptop panel. Cannot be combined with EDID fields. |
| `mode` | string | `"preferred"` | `"WxH@R"`, `"WxH"`, `"preferred"`, `"highres"`, `"highrr"`. |
| `scale` | number \| `"auto"` | `"auto"` | |
| `transform` | integer 0–7 | `0` | As in `hl.monitor`. |
| `vrr` | integer | unset | As in `hl.monitor`. |
| `binding` | `"slot"` \| `"output"` | `desktops.binding` | `"output"` gives the display its own workspaces, whatever its position. |
| `lane` | integer | — | Required with `binding = "output"`; at least `max_slots`, unique. |

`hyprctl vdprofile identify` prints a ready-to-paste `vdm.output(...)` line for every connected display.

### `vdm.profile(name, spec)`

| Field | Type | Notes |
|---|---|---|
| `outputs` | array of entries | At least one entry, at least one enabled. Order matters: it is the slot order. |
| `outputs[i].output` | string | Name of an output declaration, at most once per profile. |
| `outputs[i].position` | `"XxY"` \| `"auto"` | Logical coordinates. `"auto"` (default) means to the right of the previous entries. |
| `outputs[i].disabled` | boolean | The output is off while the profile is active. |
| `outputs[i].mode`, `scale`, `transform`, `vrr` | | Override the declaration's settings in this profile. |
| `outputs[i].mirror_of` | string | Another enabled output of the profile to mirror. |
| `outputs[i].group` | string | Desktop group of this output. Default `"main"`: all outputs switch together. |
| `outputs[i].static` | boolean | The output never changes desktop. Default `false`. |
| `extra` | table | What to do with other connected displays; default `defaults.extra`. |

The first profile whose outputs are exactly the connected ones is used; otherwise the profile with the most outputs that are all connected, treating the others as extras; otherwise none (fallback). See [design.md](design.md#choosing-a-profile).

### `extra` tables

| Field | Values | Default | Notes |
|---|---|---|---|
| `action` | `"extend"`, `"mirror"`, `"disable"` | `"extend"` | |
| `placement` | `"right"`, `"left"`, `"above"`, `"below"` | `"right"` | With `extend`, relative to the profile's layout. |
| `mirror_of` | output name | — | Required with `mirror`; not allowed in `defaults.extra`. |
| `mode` | as `vdm.output` | `"preferred"` | Unknown displays only. |
| `scale` | as `vdm.output` | `"auto"` | Unknown displays only. |
| `group` | string \| `false` | `"main"` | Desktop group of extended extras; `false` makes them static. |

### `vdm.defaults(spec)`

At most once.

| Field | Type | Default | Notes |
|---|---|---|---|
| `extra` | table | `{ action = "extend", placement = "right" }` | Default policy for extra displays, and for every display when no profile matches. |
| `debounce_ms` | integer | `500` | Wait after the last connect or disconnect before choosing a profile. |
| `notify` | boolean | `true` | Notification on profile change. |
| `notify_via` | `"hyprland"` \| `"events"` \| `"both"` | `"hyprland"` | Who shows the plugin's notifications, see [ipc.md](ipc.md#notifications). Available from v0.1. |

### Example: a laptop with several docks

A translation of a real kanshi configuration with seven profiles:

```lua
hl.plugin.load("/usr/lib/hyprland-vdm/libhyprland-vdm.so")

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm

    vdm.defaults({
        extra = { action = "extend", placement = "right" },
    })

    vdm.desktops({ count = 5, names = { "Main", "Web", "Code", "Chat", "Media" } })

    -- Internal panel: never changes port, serial is empty → connector.
    vdm.output("embedded", { connector = "eDP-1", mode = "1920x1080@60.05", scale = 1 })

    vdm.output("home_1",  { make = "Microstep", model = "MSI MD271QP", serial = "PA4H351900031", mode = "2560x1440@59.95" })
    vdm.output("home_2",  { make = "Microstep", model = "MSI MD271QP", serial = "PA4H351700135", mode = "2560x1440@59.95" })
    vdm.output("work_1",  { make = "AOC", model = "U27B3M",   serial = "17ZQ9HA009275", mode = "3840x2160@30",     scale = 1 })
    vdm.output("work_2",  { make = "AOC", model = "U27V4G6B", serial = "QABM3HA002578", mode = "3840x2160@59.997", scale = 1 })
    vdm.output("meeting_437", { model = "65BDL3000Q", mode = "1920x1080@60", scale = 1 })
    vdm.output("portable",    { model = "A05-P156AT1", mode = "1920x1080@60", scale = 1 })

    vdm.profile("home_extended", { outputs = {
        { output = "home_1",   position = "0x0" },
        { output = "home_2",   position = "2560x0" },
        { output = "portable", position = "5120x0" },
        { output = "embedded", disabled = true },
    } })

    vdm.profile("work", { outputs = {
        { output = "work_1",   position = "0x0" },
        { output = "work_2",   position = "3840x0" },
        -- Chat and mail stay on the laptop panel whatever the desktop.
        { output = "embedded", position = "7680x0", static = true },
    } })

    vdm.profile("home", {
        outputs = {
            { output = "home_1",   position = "0x0" },
            { output = "home_2",   position = "2560x0" },
            { output = "embedded", disabled = true },
        },
        -- A guest display at home is usually a TV: mirror the main monitor.
        extra = { action = "mirror", mirror_of = "home_1" },
    })

    vdm.profile("home_portable", { outputs = {
        { output = "embedded", position = "0x0" },
        { output = "portable", position = "1920x0" },
    } })

    vdm.profile("work2", { outputs = {
        { output = "embedded", position = "0x0" },
        { output = "work_2",   position = "1920x0" },
    } })

    vdm.profile("meetingroom_437", {
        outputs = {
            { output = "embedded",    position = "0x0" },
            { output = "meeting_437", position = "1920x0" },
        },
        -- Any other display in the meeting room is a projector: mirror the panel.
        extra = { action = "mirror", mirror_of = "embedded" },
    })

    vdm.profile("alone", { outputs = {
        { output = "embedded", position = "0x0" },
    } })
end
```

- kanshi's `exec` hooks become handlers of the `vdm.profile.applied` event; the script that arranged workspaces is no longer needed.
- The meeting-room and portable displays are declared by model only, because their vendor string changed in Hyprland 0.57. Check EDID values with `hyprctl vdprofile identify` while the display is connected.

### Migrating from kanshi

kanshi and the plugin cannot run together: kanshi sets outputs through wlr-output-management, which Hyprland applies over every monitor rule, the plugin's too. The plugin warns when an output is not where its profile put it.

1. Stop kanshi and keep it from starting: remove it from `hl.exec_once` (or `exec-once`), and if it runs as a service, `systemctl --user disable --now kanshi`.
2. With every display of a setup connected, run `hyprctl vdprofile identify` and paste the `vdm.output(...)` lines into the plugin section, renaming them as you like. Displays that report no EDID data (some laptop panels) get a connector selector.
3. Translate each kanshi `profile` into a `vdm.profile`:

| kanshi | hyprland-vdm |
|---|---|
| `output "Make Model Serial"` or `output DP-1` | a `vdm.output` with `make`/`model`/`serial`, or `connector` |
| `mode 2560x1440@59.95Hz` | `mode = "2560x1440@59.95"` (in `vdm.output`, or per profile entry) |
| `position 2560,0` | `position = "2560x0"` |
| `scale 1.5`, `transform 90` | `scale = 1.5`, `transform = 1` (Hyprland's numbering) |
| `output … disable` | `disabled = true` in the profile entry |
| `exec …` | an `hl.on("vdm.profile.applied", function(profile, kind) … end)` handler |
| profile order (first match wins) | exact matches in declaration order, then the best partial match |

4. Decide what happens with displays no profile mentions (`extra` in a profile, or `vdm.defaults{ extra = … }`): extend, mirror or disable. kanshi has no equivalent: it applies no profile at all.
5. Reload and check with `hyprctl vdprofile`.

The example above is the translation of a real kanshi configuration. The scripts that arranged workspaces after a profile change are not needed any more: the plugin keeps every desktop's workspaces on the right output.

### Groups and static outputs

Two monitors forming one desktop, a third one switching on its own and the laptop panel never changing:

```lua
vdm.profile("office", { outputs = {
    { output = "left",     position = "0x0" },                       -- group "main"
    { output = "right",    position = "2560x0" },                    -- group "main"
    { output = "vertical", position = "5120x0", group = "side" },
    { output = "embedded", position = "6560x0", static = true },
} })

hl.bind("SUPER + ALT + right", function() vdm.switch("next", { group = "side" }) end)
```

## Swipe

*Available from v0.3.*

```lua
vdm.desktops({ swipe = { fingers = 3, distance = 300, invert = false } })
```

| Field | Type | Default | Notes |
|---|---|---|---|
| `fingers` | integer | `3` | Fingers of the horizontal swipe. |
| `distance` | integer | `300` | Horizontal distance, in logical pixels, that completes the swipe. |
| `invert` | boolean | `false` | Swap the meaning of left and right. |

Remove Hyprland's own workspace swipe gestures with the same number of fingers: they would move single monitors to workspaces outside the plugin's range.
