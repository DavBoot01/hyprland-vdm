# Configuration

hyprland-vdm is configured in Hyprland's Lua configuration (`hyprland.lua`), through the functions it registers under `hl.plugin.vdm`. The configuration is the only source of truth: everything is rebuilt on every reload. This page is the reference of every function and field; for a walk through the features with examples, start with the [user guide](guide.md). How the options work together is explained in [design.md](design.md).

> **Status (v0.11).** Every option on this page works. The sections below say since when each part is available.

## Loading the plugin

```lua
hl.plugin.load("/usr/lib/hyprland-vdm/libhyprland-vdm.so")

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    -- vdm.desktops(...), vdm.output(...), vdm.profile(...), keybinds
end
```

The `if hl.plugin.vdm then` guard is required. Hyprland parses the configuration once before the plugin exists and reloads it right after loading it, so the plugin section must be skipped on the first pass. A plugin loaded by hand (`hyprctl plugin load`) also triggers a reload, so the section runs in both cases.

Installed with hyprpm (*from v0.11.1*, see the [README](../README.md#with-hyprpm)), the plugin is loaded by `hyprpm reload` instead of `hl.plugin.load`; it triggers the same reload, so the guarded section is the same:

```lua
hl.permission("/usr/(bin|local/bin)/hyprpm", "plugin", "allow") -- if plugin permissions are enforced
hl.on("hyprland.start", function() hl.exec_cmd("hyprpm reload") end)

if hl.plugin.vdm then
    -- plugin configuration
end
```

Invalid declarations raise a Lua error, shown in Hyprland's configuration error overlay with the function, the declaration and the field at fault. A configuration with errors leaves the previous valid state in place.

## Desktops

*Available from v0.1.*

`vdm.desktops(spec)`, at most once, only from the configuration file. Unknown fields and wrong types are errors:

| Field | Type | Default | Notes |
|---|---|---|---|
| `count` | integer | `5` | Fixed number of desktops, `1 ≤ count < stride`. Not with `min`, `max` or `dynamic`. |
| `min` | integer | `1` | Variable number (v0.5): there are never fewer desktops. See [Dynamic desktops](#dynamic-desktops). |
| `max` | integer | `stride − 1` | Variable number (v0.5): there are never more desktops, `min ≤ max < stride`. Required with `dynamic`. |
| `dynamic` | table \| `false` | `false` | `{ spare = 1, shrink_delay_ms = 1000 }` (v0.5): keep `spare` empty desktops at the end. Needs `max` and `min < max`. |
| `names` | array of strings | `{}` | Display names, unique; missing entries default to the desktop number. Entries beyond the maximum are ignored. |
| `stride` | integer | `100` | Distance between lanes in the workspace id space. |
| `max_slots` | integer | `4` | Number of lanes reserved for slots. |
| `binding` | `"slot"` \| `"output"` | `"slot"` | Default workspace binding of outputs. |
| `wrap` | boolean | `true` | `next` and `prev` wrap around. |
| `back_and_forth` | boolean | `false` | Switching to the desktop already shown goes to the previous one, as in i3 (v0.6). Only `switch` with a number from a keybind, `vdctl` or Lua. See [Docking](#docking). |
| `sync_external` | boolean | `true` | Follow workspace changes made outside the plugin. |
| `name_template` | string | `"{name}:{target}"` | Workspace name; `{name}`, `{index}` and `{target}` are replaced. |
| `swipe` | table \| `false` | `false` | Swipe between desktops, see [Swipe](#swipe). |
| `notify` | boolean | `false` | Notification on every desktop change. |
| `layout`, `layout_opts`, `gaps_in`, `gaps_out`, `border_size`, `no_rounding`, `no_shadow`, `decorate`, `wallpaper` | | unset | Defaults of every desktop's properties (v0.9), see [Desktop properties](#desktop-properties). |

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

    -- Open Thunderbird on desktop 4 of the first monitor (see Application rules).
    vdm.app_rule({ match = { class = "thunderbird" }, desktop = 4, slot = 0 })
end
```

The plugin owns the workspace ids `lane × stride + 1 … lane × stride + max` (1–5, 101–105, … with the defaults, where `max` is `count`). Workspaces outside this range, named workspaces and special workspaces are never touched, but for the plugin's own [scratchpads](#scratchpads) (`special:vdm-…`, *from v0.10*). A user workspace rule on a single id inside the range is overridden by the plugin, with a warning.

### Dynamic desktops

*Available from v0.5.*

With `min` or `max` the number of desktops changes at runtime, between `min` and `max`; it starts at `min`. Without them, `count` fixes it as before.

- `vdm.create(name?)` (or `hyprctl vdctl create [name]`) adds a desktop at the end. It takes the configured name of its position, or its number, unless a name is given. Nothing switches.
- `vdm.destroy(desktop?)` (or `hyprctl vdctl destroy [n|current]`) removes a desktop; without an argument, the active desktop of the focused output. Its windows go to the previous desktop (desktop 1: desktop 2 joins it), and the following desktops move down by one with their windows and names. A group that showed a removed or renumbered desktop shows the same windows under the new number.
- A configuration reload keeps the number of desktops within the new `min` and `max`; names go back to the configured ones by position. Loading the plugin with windows on desktops beyond `min` starts with enough desktops to include them.
- Only existing desktops can be reached: `switch`, `next`, `prev` and swipe stay within them, and a workspace beyond them shown by a native command is not followed (warning `beyond_count`).

With `dynamic`, the number follows the windows as in GNOME: there are always `spare` empty desktops at the end. Using the last empty desktop adds another at once; an extra empty desktop at the end goes after `shrink_delay_ms` without changes, unless an output shows it. `create` is refused, and so is a `destroy` that spare would undo.

```lua
vdm.desktops({ min = 1, max = 9, dynamic = { spare = 1 }, names = { "Main", "Web" } })
for i = 1, 9 do
    hl.bind("SUPER + " .. i, function() vdm.switch(i) end) -- an error until desktop i exists
end
hl.bind("SUPER + CTRL + W", function() vdm.destroy() end)
```

### Desktop properties

*Available from v0.9.*

Each desktop can have its own layout, gaps, border, decorations and wallpaper. The fields set in `vdm.desktops` are the defaults of every desktop; `vdm.desktop(n, spec)`, after `vdm.desktops` and at most once per desktop, sets those of desktop `n` (`1 … max`, also desktops that do not exist yet):

| Field | Type | Notes |
|---|---|---|
| `layout` | string | Hyprland layout: `dwindle`, `master`, `scrolling`, `monocle`, or one a plugin adds. |
| `layout_opts` | table | Options of the layout, as `hl.workspace_rule{ layout_opts = … }` takes them, e.g. `{ orientation = "left" }`. Set as a whole. |
| `gaps_in`, `gaps_out` | integer \| string | Pixels; a string of one to four values as CSS margins (`"0 8"`: top and bottom 0, sides 8). |
| `border_size` | integer | Border width in pixels, `≥ 0`. |
| `no_rounding`, `no_shadow` | boolean | Square corners, no shadow. |
| `decorate` | boolean | `false`: windows without decorations. |
| `wallpaper` | string | Path of an image (`~` is the home directory). The plugin does not draw it: see below. |

```lua
vdm.desktops({ count = 5, names = { "Main", "Web", "Code", "Chat", "Media" },
               wallpaper = "~/Pictures/Wallpapers/default.jpg" })
vdm.desktop(3, { layout = "master", layout_opts = { orientation = "left" }, gaps_out = "0 8",
                 wallpaper = "~/Pictures/Wallpapers/code.jpg" })
vdm.desktop(5, { layout = "monocle", border_size = 0, no_rounding = true })
```

- The properties go into the workspace rules the plugin installs for the desktop on every lane, so they apply on every output, also to workspaces not shown. They win over `hl.workspace_rule` with selectors (`m[DP-2]`, `w[t1]`) for the fields they set; a field left unset keeps Hyprland's value (the selector rules, then the general settings). Static outputs get the defaults only.
- When a desktop is destroyed, the following ones keep their own properties under their new number; the defaults stay for every number.
- At runtime, until the next reload: `hyprctl vdctl desktop <n|current> set layout=scrolling gaps_out=0,8` and `reset [field…]`, or `vdm.set_properties(n, spec)` and `vdm.reset_properties(n, fields)`. With `persist`, they come back with the session. See [ipc.md](ipc.md#commands).

**Wallpapers.** The plugin keeps out of the wallpaper tool: it posts which wallpaper each output should have (`vdstatus` `slots[].wallpaper` and the `vdm.wallpapers` event, with every output, whenever one changes) and a script applies it. [`contrib/wallpaper/vdm-wallpaper.sh`](../contrib/wallpaper/README.md) is an example for hyprpaper.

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
| `lid` | boolean | `false` | The laptop panel: left out while the lid is closed and another display is connected (v0.6). At most one output. See [Docking](#docking). |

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
| `restore` | boolean | `true` | Windows the plugin moved away from a display that went away go back to it when it returns (v0.6). See [Docking](#docking). |
| `persist` | boolean | `true` | Keep the session in `$XDG_STATE_HOME/hyprland-vdm/session.json` (v0.7): desktops, runtime names, the desktop each group shows, the forced profile, the lid override, and where each window is. After a restart of Hyprland they come back, and applications opened again go back to their place. `false`: no file is read or written, and an existing one is left as it is. See [Sessions](#sessions). |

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

    vdm.output("home_1",  { make = "Microstep", model = "MSI MD271QP", serial = "SN0000001", mode = "2560x1440@59.95" })
    vdm.output("home_2",  { make = "Microstep", model = "MSI MD271QP", serial = "SN0000002", mode = "2560x1440@59.95" })
    vdm.output("work_1",  { make = "AOC", model = "U27B3M",   serial = "SN0000003", mode = "3840x2160@30",     scale = 1 })
    vdm.output("work_2",  { make = "AOC", model = "U27V4G6B", serial = "SN0000004", mode = "3840x2160@59.997", scale = 1 })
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

### Docking

*Available from v0.6.* Three things for a laptop that moves between desks (see [design.md](design.md#docking)):

- **Windows back on their display** (`defaults.restore`, on by default). When a display goes away, the plugin moves its windows to the first remaining slot of the group, on the same desktop; each of them remembers the display (its declaration, else make, model and serial, else its connector). When that display gets a slot again, at the same desk or another, the windows go back to it, on the desktop they are on then, with their floating position and fullscreen mode. A window you move to another display, or close, forgets it. `hyprctl vdwindows` shows each window's `home`.
- **Lid** (`lid = true` on the panel's declaration). With the lid closed and another display connected, the panel leaves the connected set and every profile, and the profile is chosen on what is left: no profile needs a "closed" twin. The panel is turned off and its windows wait for it on the other displays. With the lid closed and nothing else connected, nothing changes (suspending is logind's job). The plugin follows the lid switch itself; `hyprctl vdctl lid closed|open|auto` overrides it.
- **Previous desktop.** `vdm.switch("last")` goes back to the desktop shown before; `back_and_forth = true` makes the desktop's own key do it.

```lua
vdm.desktops({ count = 5, back_and_forth = true })
vdm.output("embedded", { connector = "eDP-1", mode = "1920x1080@60.05", scale = 1, lid = true })
hl.bind("SUPER + grave", function() vdm.switch("last") end)
hl.on("vdm.lid.changed", function(closed) print("lid " .. (closed and "closed" or "open")) end)
```

With the profiles of the example above and the lid closed: `work` becomes `work_1` and `work_2`, `home` stays `home_1` and `home_2`, `home_portable` becomes `portable` alone, and `alone` is never chosen.

### Capturing a layout

*Available from v0.8.* Instead of writing a profile by hand, arrange the displays of a desk and let the plugin print the profile (see [design.md](design.md#capturing-a-layout)):

1. `hyprctl vdctl layout edit` (or `vdm.layout("edit")`): the plugin stops applying its profiles and stops warning about outputs that are not where it put them. Desktops and windows stay as they are.
2. Arrange the displays with any tool that works with Hyprland 0.57: wdisplays or wlr-randr (output management), or `hyprctl eval 'hl.monitor({ output = "DP-3", position = "2560x0", scale = 1 })'`. nwg-displays does not work with a Lua configuration. Close wdisplays when done: while it is open it keeps overriding the plugin.
3. `hyprctl vdprofile capture <name>` prints a `vdm.output(...)` line for each display no declaration recognises and the `vdm.profile(<name>, …)` block: positions, the mode, scale, transform and vrr that differ from the declarations, displays turned off (`disabled = true`) and mirroring (`mirror_of`). Slots go from left to right. With the name of an existing profile, its groups, static outputs and `extra` are kept and the text says it replaces it.
4. Paste the text into the plugin section (replacing the old profile, if any) and reload: the editing ends and the new profile is selected, with the displays where they are.

`hyprctl vdctl layout cancel` ends the editing without capturing: the displays go back to the active profile. Connecting or disconnecting a display, or closing the lid, cancels it too. Warnings come first in the text as comments: another profile declared before that matches the same displays exactly (it would win), identical displays without serial, displays without EDID data.

```text
$ hyprctl vdprofile capture home
-- replaces profile "home"
vdm.profile("home", { outputs = {
    { output = "home_2", position = "0x0", scale = 1 },
    { output = "home_1", position = "2560x0", scale = 1 },
    { output = "embedded", disabled = true },
}, extra = { action = "mirror", mirror_of = "home_1" } })
```

With the lid closed the laptop panel is left out of the arrangement, as profile selection leaves it out: re-capturing a profile that lists the panel keeps the panel's entry as it was, so the profile still works with the lid open. A declaration with `scale = "auto"` gets the scale written in every captured entry, because the plugin cannot tell which scale auto picks.

### Migrating from kanshi

kanshi and the plugin cannot run together: kanshi sets outputs through wlr-output-management, which Hyprland applies over every monitor rule, the plugin's too. The plugin warns when an output is not where its profile put it.

1. Stop kanshi and keep it from starting: remove it from your autostart (`hl.on("hyprland.start", …)` or `exec-once`), and if it runs as a service, `systemctl --user disable --now kanshi`.
2. With every display of a setup connected, run `hyprctl vdprofile identify` and paste the `vdm.output(...)` lines into the plugin section, renaming them as you like. Displays that report no EDID data (some laptop panels) get a connector selector. Or, with the displays arranged as kanshi had them (from v0.8), [capture the layout](#capturing-a-layout): the declarations and the profile come together.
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

## Sessions

From v0.7 the plugin keeps its state across a plugin reload and a restart of Hyprland, in `$XDG_STATE_HOME/hyprland-vdm/session.json` (`~/.local/state/hyprland-vdm/session.json` by default). The file is written a second after every change and when the plugin unloads or Hyprland exits; nothing is written before the first configuration without errors. Turn it off with `vdm.defaults({ persist = false })`.

What comes back:

- the number of desktops, within `min` and `max` (with a fixed number, the configuration's), and the names given at runtime;
- the desktop each group shows and its previous desktop (after a plugin reload the desktop the outputs show stays);
- a profile forced with `vdctl profile`, if it still applies, and a lid override;
- after a plugin reload, the windows waiting to go back to a display that went away;
- after a restart, a *place* for every window that was open: the next window that opens with the same class and initial title (else the same class) goes to the same desktop on the same display, floating geometry and fullscreen included; a window that was in a [scratchpad](#scratchpads) goes back into it (*from v0.10*). Each place is used once and waits until a window takes it; `hyprctl vdctl session forget` drops the ones still waiting. A window launched with `vdctl exec` goes where the launch says, and places win over application rules.

The plugin does not launch applications: start them as usual (autostart) and they find their place. A file written by a Hyprland instance that is still running is neither read nor written (`session_ignored` warning); an unreadable file is renamed `session.json.bad`. `hyprctl vdsession` shows the file and the places waiting, see [ipc.md](ipc.md#vdsession).

## Scratchpads

*Available from v0.10.*

A scratchpad is a workspace shown above the current one on an output and hidden again with a key, the usual home of a drop-down terminal. Hyprland's special workspaces are global; the plugin gives **every desktop its own**: summoned on desktop 3, `term` is desktop 3's terminal, with its own shell.

```lua
vdm.scratchpad("term", { exec = "kitty --class vdm-term" })
vdm.scratchpad("notes", { exec = "obsidian" })
hl.bind("SUPER + grave", function() vdm.toggle_scratchpad("term") end)
hl.bind("SUPER + N", function() vdm.toggle_scratchpad("notes") end)
hl.bind("SUPER + SHIFT + grave", function() vdm.move_to_scratchpad("term") end)
```

`vdm.scratchpad(name, spec)` declares a scratchpad every desktop has. The name is 1 to 32 characters among `a–z`, `0–9`, `_` and `-`; `exec` (optional) is the command run through `/bin/sh -c` when the scratchpad is summoned with no window in it.

- **Toggle** (`vdm.toggle_scratchpad(name)`, `hyprctl vdctl scratchpad toggle <name>`) acts on the current desktop (the focused output's group; on a static output, group `main`'s), on the focused output: it opens the scratchpad, runs its command first when it is empty, closes it when it is open there, or brings it over when it is open on another output.
- **Move** (`vdm.move_to_scratchpad(name, address?)`, `vdctl scratchpad move <name> [window=<address>]`) puts the focused window (or the one given) into the current desktop's scratchpad and shows the scratchpad on the focused output, with the window focused; a window already in it goes back to the current desktop on the focused output, and the scratchpad closes when it is left empty.
- A floating window bigger than the output, or out of it, is fitted in the output, centred, when its scratchpad is shown or when it is moved in or out.
- **Switching** away from a desktop closes its scratchpads open on the group's outputs; the new desktop's stay closed until summoned. Your own special workspaces are left alone.
- When a desktop is destroyed, its scratchpads' windows go to the previous desktop's of the same name and the following desktops' are renumbered with them. A window in a scratchpad keeps its desktop from being removed by spare desktops, and a [session](#sessions) puts it back into its scratchpad after a restart.

Each scratchpad is the special workspace `special:vdm-<desktop>-<name>`. How its windows look (floating, size, position) is up to your window rules, for example on the class the command sets:

```lua
hl.window_rule({ match = { class = "vdm-term" }, float = true, size = "monitor_w*0.6 monitor_h*0.5",
                 center = true, suppress_event = "maximize" })
```

Sizes are expressions of `monitor_w` and `monitor_h` (Hyprland 0.57 ignores `"60% 50%"`). `suppress_event = "maximize"` matters for applications that remember their last window state: kitty, closed maximized or tiled, asks to open maximized, also in a scratchpad.

## Sticky windows

*Available from v0.11.*

A sticky window is on every desktop of its output: a music player, a video call or a chat that should stay at hand. When the output's group switches desktop, the window is on the new desktop too. Floating and tiled windows can both be sticky.

```lua
hl.bind("SUPER + P", function() vdm.toggle_sticky() end)
vdm.app_rule({ match = { class = "^(Spotify|mpv)$" }, sticky = true })
```

- **Toggle** (`vdm.toggle_sticky(address?)`, `hyprctl vdctl sticky <on|off|toggle> [window=<address>]`) makes the focused window (or the one given) sticky, or ordinary again. An ordinary window again stays on the desktop shown at that moment.
- **Rules**: an [application rule](#application-rules) with `sticky = true` makes matching windows sticky when they open; `hyprctl vdctl apply_rules` makes the open ones sticky. Such a rule has only `match` and `name`: the window opens where it would without the rule. To choose the output, add a `monitor` to your own `hl.window_rule`. The rule also gives the windows the tag `vdm-sticky`, which your rules can match (`match = { tag = "vdm-sticky" }`).
- A sticky window follows **its output**: moved to another output, it follows that one. Floating windows are pinned with Hyprland's pin (`pinned` in `hyprctl clients`), so they stay above the tiled windows; tiled and fullscreen windows are moved by the plugin to the new desktop before it shows, keeping fullscreen. A focused sticky window keeps the focus after a switch.
- **Moving** a sticky window to a desktop (`vdctl move`, `vdm.move_window`) or into a [scratchpad](#scratchpads) makes it ordinary again. A window on a special workspace cannot be sticky.
- A sticky window does not keep a desktop occupied for spare desktops, and a [session](#sessions) makes it sticky again after a restart, on the desktop its display shows. On a static output it has nothing to follow until it is on a managed output.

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

## Application rules

*Available from v0.4.*

`vdm.app_rule(spec)`, any number of times, only from the configuration file, after `vdm.desktops` and the `vdm.output` declarations it names. Each rule opens matching windows on a desktop:

| Field | Type | Default | Notes |
|---|---|---|---|
| `match` | table | required | Hyprland match properties, as in `hl.window_rule`: `class`, `title`, `initial_class`, `initial_title`, `tag`, `xwayland`, … Values are strings (regular expressions where Hyprland uses them), booleans or integers. |
| `desktop` | integer | required | `1 … max`. A desktop that does not exist yet uses the last one until it does. Not with `sticky`. |
| `slot` | integer | — | The slot using lane `slot` (`0 … max_slots − 1`). |
| `output` | string | — | A `vdm.output` name (resolved through the active profile) or a connector. |
| `group` | string | — | The first slot of the group. |
| `follow` | boolean | `false` | Switch the group to the desktop when the window opens; otherwise the window opens without changing anything. |
| `name` | string | `"rule <n>"` | Shown by `vdrules`; unique. |
| `sticky` | boolean | `false` | *From v0.11.* Make matching windows [sticky](#sticky-windows) instead of placing them: then the rule has only `match` and `name`. |

Give at most one of `slot`, `output` and `group`. Without any, the window opens on the desktop of the output that has keyboard focus. A static output has only desktop 1, so a rule that targets it uses that one. When the target has no managed slot at the moment (output not connected, empty group), the window goes to the first slot of group `main`.

```lua
vdm.app_rule({ match = { class = "thunderbird" },      desktop = 4, output = "laptop" })
vdm.app_rule({ match = { class = "^(Slack|discord)$" }, desktop = 4, group = "work" })
vdm.app_rule({ match = { initial_title = "Spotify" }, desktop = 5, follow = true })
```

The rules are real Hyprland window rules, installed after your configuration: their workspace wins over a `workspace` or `monitor` set by `hl.window_rule` for the same window, and every other effect of your rules still applies. They act when a window opens; `hyprctl vdctl apply_rules` (or `vdm.apply_rules()`) moves the windows already open. `hyprctl vdrules` shows each rule and where it places windows now.

To launch an application on a desktop from a keybind, use `vdm.exec(command, { desktop, slot | output | group, follow })`: the windows of that process open there, whatever the rules say. Applications that hand the launch to an instance already running (most browsers) open their window in that instance, which the placement does not reach.

```lua
hl.bind("SUPER + M", function() vdm.exec("thunderbird", { desktop = 4, output = "laptop", follow = true }) end)
```
