# User guide

This guide explains what hyprland-vdm does and how to set it up in `hyprland.lua`, one feature at a time, with examples ready to copy. It ends with a complete configuration and a table of every Lua function. The exact list of fields and their limits is in [configuration.md](configuration.md); the interface for shells, bars and scripts is in [ipc.md](ipc.md); how and why things work as they do is in [design.md](design.md).

## Contents

- [The idea](#the-idea)
- [Loading the plugin](#loading-the-plugin)
- [A first configuration](#a-first-configuration)
- [Desktops](#desktops)
- [Keybinds](#keybinds)
- [Monitors and profiles](#monitors-and-profiles)
- [Groups and static monitors](#groups-and-static-monitors)
- [A laptop that moves between desks](#a-laptop-that-moves-between-desks)
- [Opening applications on a desktop](#opening-applications-on-a-desktop)
- [A look for each desktop](#a-look-for-each-desktop)
- [Wallpapers](#wallpapers)
- [Scratchpads](#scratchpads)
- [Sticky windows](#sticky-windows)
- [Touchpad swipe](#touchpad-swipe)
- [Sessions](#sessions)
- [Reacting to the plugin from Lua](#reacting-to-the-plugin-from-lua)
- [Scripts and the command line](#scripts-and-the-command-line)
- [A complete configuration](#a-complete-configuration)
- [Lua functions at a glance](#lua-functions-at-a-glance)
- [Trying a configuration safely](#trying-a-configuration-safely)
- [Troubleshooting](#troubleshooting)

## The idea

Hyprland gives each monitor its own workspaces, and you switch them one monitor at a time. With hyprland-vdm you switch **desktops**: a desktop is one workspace on every monitor, and switching to desktop 3 changes every monitor at once, as on GNOME, KDE or Windows with several screens.

A few words come back throughout this guide:

| Word | Meaning |
|---|---|
| **Desktop** | A numbered set of workspaces, one per monitor, shown together. |
| **Output** | A monitor. In the configuration you give each monitor a name (`home_left`, `laptop`) and say how to recognise it. |
| **Profile** | The arrangement of the monitors of one desk: which ones, where, with which mode and scale. The plugin picks the right profile when monitors are plugged in or out, so it replaces kanshi. |
| **Slot** | The position of a monitor in the active profile: slot 0 is the first one listed, slot 1 the second. A slot keeps its workspaces whatever monitor sits in it. |
| **Group** | Monitors that switch together. Normally every monitor is in the group `main`; you can make a monitor switch on its own, or never switch (**static**). |

The plugin keeps the workspaces in a fixed numbering: desktop `d` on slot `s` is workspace `s × 100 + d`. With two monitors and five desktops, the left monitor shows workspaces 1–5 and the right one 101–105. You rarely need these numbers, but they explain what `hyprctl workspaces` shows. Workspaces outside this range, named workspaces and your own special workspaces are never touched.

## Loading the plugin

Hyprland reads `hyprland.lua` once **before** the plugin is loaded, and again right after loading it. The plugin's functions exist only in the second pass, so everything that uses them goes inside `if hl.plugin.vdm then … end`:

```lua
-- Not needed when hyprpm loads the plugin, see below.
hl.plugin.load("/usr/lib/hyprland-vdm/libhyprland-vdm.so")

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    -- everything about the plugin goes here
end
```

The path depends on how you installed it: `/usr/lib/hyprland-vdm/libhyprland-vdm.so` with the Arch package, `~/.config/hypr/plugins/libhyprland-vdm.so` with `just install`. With **hyprpm** you do not call `hl.plugin.load`; hyprpm loads the enabled plugins when Hyprland starts:

```lua
hl.permission("/usr/(bin|local/bin)/hyprpm", "plugin", "allow") -- if plugin permissions are enforced
hl.on("hyprland.start", function() hl.exec_cmd("hyprpm reload") end)

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    -- …
end
```

Three rules about where things go:

- **Put the plugin section after your `hl.monitor` rules.** The plugin installs its own monitor rules for its profiles; an `hl.monitor` rule for the same monitor written later would win.
- **Declare in order:** `vdm.desktops` first, then `vdm.output`, then `vdm.profile`, `vdm.desktop`, `vdm.scratchpad` and `vdm.app_rule`. Every declaration is checked when it is made, against what was declared before it.
- **Configuration functions run only while the file is read; runtime functions only after.** `vdm.desktops(…)` in a keybind, or `vdm.switch(2)` at the top level of the file, raise an error. Runtime functions belong inside `function() … end` callbacks.

A mistake in a declaration shows up in Hyprland's red configuration error overlay, with the function, the declaration and the field at fault, for example that output `home_rigth` named in a profile is not declared. While the configuration has errors, the plugin keeps the last valid one.

## A first configuration

Five named desktops, the usual keybinds, nothing about monitors yet: every connected monitor takes part, in the order Hyprland lists them.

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
end
```

Remove your old `SUPER + 1…9` binds to `workspace N` first: they would show a workspace on one monitor only. If one is left, the plugin notices that a desktop's workspace was shown and switches the other monitors too (`sync_external`), but the plugin's own functions are cleaner.

Reload (`hyprctl reload`) and check with `hyprctl vdstatus`: it lists the desktops, the monitors (slots) and the desktop each group shows.

## Desktops

`vdm.desktops(spec)` is called once. The fields you will use most:

```lua
vdm.desktops({
    count = 5,                                   -- how many desktops
    names = { "Main", "Web", "Code", "Chat" },   -- desktop 5 is called "5"
    wrap = true,                                 -- next after the last goes to the first
    back_and_forth = false,                      -- SUPER + 2 on desktop 2 goes back to the previous one
    notify = false,                              -- a notification on every switch
})
```

### A fixed or a changing number of desktops

`count` fixes the number. With `min` and `max` instead, desktops can be added and removed while you work:

```lua
vdm.desktops({ min = 2, max = 9, names = { "Main", "Web" } })

hl.bind("SUPER + CTRL + N", function() vdm.create() end)    -- a new desktop at the end
hl.bind("SUPER + CTRL + W", function() vdm.destroy() end)   -- remove the current one
```

`vdm.create(name)` adds a desktop at the end (the name is optional) and returns its number. `vdm.destroy()` removes the desktop you are on; its windows go to the previous desktop, and the following desktops move down by one with their windows and names.

With `dynamic`, the plugin does it for you, as GNOME does: there is always one empty desktop at the end. Put a window on it and a new empty one appears; leave the last two empty and one goes away a second later.

```lua
vdm.desktops({ min = 1, max = 9, dynamic = { spare = 1, shrink_delay_ms = 1000 } })
for i = 1, 9 do
    hl.bind("SUPER + " .. i, function() vdm.switch(i) end) -- an error while desktop i does not exist
end
```

Only existing desktops can be reached: `vdm.switch(7)` with four desktops is an error, and `next` stops at (or wraps from) the last one.

### Names

Names come from `names` by position; a missing name is the desktop's number. They are shown by bars and shells, and they are part of the workspace names (`Web:0`, `Web:1`; see `name_template` in [configuration.md](configuration.md#desktops)). `vdm.rename(2, "Mail")` or `hyprctl vdctl rename 2 Mail` changes a name until the next reload.

## Keybinds

Runtime functions go straight into `hl.bind` callbacks. A collection to pick from:

```lua
local vdm = hl.plugin.vdm

-- Desktops
for i = 1, 9 do
    hl.bind("SUPER + " .. i,         function() vdm.switch(i) end)
    hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end) -- move and go
    hl.bind("SUPER + ALT + " .. i,   function() vdm.move_window(i) end)                    -- move, stay
end
hl.bind("SUPER + CTRL + right", function() vdm.switch("next") end)
hl.bind("SUPER + CTRL + left",  function() vdm.switch("prev") end)
hl.bind("SUPER + grave",        function() vdm.switch("last") end)  -- the desktop shown before

-- The window to the same desktop on the next monitor (slot 1)
hl.bind("SUPER + SHIFT + period", function()
    local status = vdm.status()
    local active = status.groups[1].active
    vdm.move_window(active, { slot = 1 })
end)
```

`vdm.switch(target, opts)` takes a number, `"next"`, `"prev"` or `"last"`, and switches the group of the focused monitor. `opts.group = "side"` or `opts.output = "DP-3"` switches another group. Switching never moves the keyboard focus to another monitor and never moves the cursor.

`vdm.move_window(desktop, opts)` moves the focused window, or `opts.window` (an address such as `"0x55d1c2a0b3f0"`). It stays on its monitor unless `opts.slot` or `opts.output` says otherwise; `opts.follow` switches to the desktop after the move. A floating window keeps its place relative to the monitor, or goes to `opts.x`, `opts.y` (pixels from the monitor's top left corner).

`vdm.status()` returns the same table as `hyprctl -j vdstatus`, so keybinds can make decisions on the current state, as above.

## Monitors and profiles

Without any monitor declaration the plugin uses the monitors as Hyprland arranges them, slot by slot from Hyprland's order. This is enough on a desktop computer with a fixed setup. On a laptop that moves between desks, or when you want the monitor order never to change, declare the monitors and the profiles: the plugin then arranges the monitors itself, as kanshi does. **Turn kanshi off**, the two would fight over the monitors (see [Migrating from kanshi](configuration.md#migrating-from-kanshi)).

### 1. Name the monitors

Connect the monitors and run:

```text
$ hyprctl vdprofile identify
vdm.output("dp_3", { make = "Dell Inc.", model = "DELL U2720Q", serial = "ABC1234", mode = "3840x2160@60" })
vdm.output("dp_4", { make = "Dell Inc.", model = "DELL U2720Q", serial = "XYZ9876", mode = "3840x2160@60" })
vdm.output("edp_1", { connector = "eDP-1", mode = "1920x1200@60" })
```

Paste the lines after `vdm.desktops` and give them names that mean something to you. A monitor is recognised by its make, model and serial (any combination), whatever port it is plugged into, so two identical monitors are told apart by their serials. A laptop panel, which never changes port, is recognised by its connector. Each declaration can set `mode`, `scale`, `transform` and `vrr`, as `hl.monitor` does.

```lua
vdm.output("left",   { make = "Dell Inc.", model = "DELL U2720Q", serial = "ABC1234", mode = "3840x2160@60", scale = 1.5 })
vdm.output("right",  { make = "Dell Inc.", model = "DELL U2720Q", serial = "XYZ9876", mode = "3840x2160@60", scale = 1.5 })
vdm.output("laptop", { connector = "eDP-1", mode = "1920x1200@60", scale = 1.25, lid = true })
```

### 2. Describe each desk

A profile lists the monitors of one desk, **in slot order**, with their position in logical pixels:

```lua
vdm.profile("desk", { outputs = {
    { output = "left",   position = "0x0" },
    { output = "right",  position = "2560x0" },
    { output = "laptop", disabled = true },        -- the panel is off at this desk
} })

vdm.profile("alone", { outputs = {
    { output = "laptop", position = "0x0" },
} })
```

When monitors are plugged in or out, the plugin waits half a second (`vdm.defaults{ debounce_ms = … }`) and picks:

1. the first profile whose monitors are **exactly** the connected ones;
2. otherwise the profile with the most monitors that are all connected; the others are **extras**;
3. otherwise none: every monitor is treated as an extra.

What happens to extras is decided by `extra`, in the profile or for all of them in `vdm.defaults`: `extend` (to the `right`, `left`, `above` or `below`), `mirror` another monitor, or `disable`.

```lua
vdm.defaults({ extra = { action = "extend", placement = "right" } })

vdm.profile("home", {
    outputs = { { output = "left", position = "0x0" }, { output = "right", position = "2560x0" } },
    extra = { action = "mirror", mirror_of = "left" },   -- a guest display at home is the TV
})
```

A profile entry can also override the declaration's `mode`, `scale`, `transform` and `vrr` for that desk, or mirror another monitor with `mirror_of`.

### 3. Or arrange them with the mouse

Instead of writing positions by hand, arrange the monitors with a graphical tool and let the plugin write the profile:

1. `hyprctl vdctl layout edit`: the plugin stops arranging the monitors;
2. arrange them with wdisplays (or `wlr-randr`), then close it;
3. `hyprctl vdprofile capture desk` prints the `vdm.output` lines for unknown monitors and the `vdm.profile("desk", …)` block;
4. paste it into the configuration, replacing the old profile, and reload.

`hyprctl vdctl layout cancel` gives up and puts the monitors back. Details in [Capturing a layout](configuration.md#capturing-a-layout).

### Choosing a profile by hand

`hyprctl vdctl profile alone` (or `vdm.use_profile("alone")`) forces a profile whose monitors are connected, for example to present with the laptop panel only; `hyprctl vdctl profile auto` goes back to automatic choice. `hyprctl vdprofile` shows the connected monitors, the profile chosen and why.

## Groups and static monitors

All monitors switch together unless you say otherwise in the profile. `group` puts a monitor in a group of its own, which switches independently; `static` keeps a monitor on one workspace forever, useful for a panel that always shows chat and mail:

```lua
vdm.profile("office", { outputs = {
    { output = "left",     position = "0x0" },                     -- group "main"
    { output = "right",    position = "2560x0" },                  -- group "main"
    { output = "vertical", position = "5120x0", group = "side" },  -- switches on its own
    { output = "laptop",   position = "6560x0", static = true },   -- never switches
} })

hl.bind("SUPER + ALT + right", function() vdm.switch("next", { group = "side" }) end)
hl.bind("SUPER + ALT + left",  function() vdm.switch("prev", { group = "side" }) end)
```

`SUPER + 3` switches the group of the monitor with the keyboard focus: on `vertical` it switches `side`, on `left` or `right` it switches `main`. On a static monitor it switches `main`.

Normally a monitor's workspaces belong to its slot: the first monitor of any profile shows workspaces 1–5. `binding = "output"` with a `lane` gives a monitor workspaces of its own instead, which follow the physical display wherever it is:

```lua
vdm.desktops({ count = 5, max_slots = 4 })
vdm.output("tv", { model = "LG TV", binding = "output", lane = 10 })  -- always workspaces 1001–1005
```

## A laptop that moves between desks

Three things make docking painless; the first one is on by default.

- **Windows go back to their monitor.** When a monitor is unplugged, its windows move to another monitor of the same group, on the same desktop. Plug it in again, at this desk or another, and they go back to it, with their floating position and fullscreen state. Turn it off with `vdm.defaults({ restore = false })`.
- **The lid.** With `lid = true` on the panel's declaration, closing the lid while another monitor is connected takes the panel out: it is turned off, its windows wait on the other monitors, and the profile is chosen on what is left. No profile needs a "lid closed" twin. With nothing else connected, closing the lid changes nothing (suspending is logind's job). `hyprctl vdctl lid closed|open|auto` overrides the switch.
- **Back to the previous desktop.** `vdm.switch("last")`, or `back_and_forth = true` so that a desktop's own key takes you back.

```lua
vdm.desktops({ count = 5, back_and_forth = true })
vdm.output("laptop", { connector = "eDP-1", scale = 1.25, lid = true })
hl.bind("SUPER + grave", function() vdm.switch("last") end)
```

## Opening applications on a desktop

### Application rules

`vdm.app_rule` opens matching windows on a desktop, and optionally on a monitor:

```lua
vdm.app_rule({ match = { class = "thunderbird" },        desktop = 4, output = "laptop" })
vdm.app_rule({ match = { class = "^(Slack|discord)$" },  desktop = 4, group = "side" })
vdm.app_rule({ match = { initial_title = "Spotify" },    desktop = 5, follow = true })
vdm.app_rule({ match = { class = "firefox" },            desktop = 2, slot = 0, name = "browser" })
```

- `match` takes the same properties as `hl.window_rule` (`class`, `title`, `initial_class`, `initial_title`, `tag`, `xwayland`, …), regular expressions where Hyprland uses them.
- The monitor is `slot` (a position), `output` (a declared name or a connector) or `group` (its first monitor), at most one of them. Without any, the window opens on the monitor with the keyboard focus. If that monitor is not connected now, the window goes to the first monitor of `main`.
- `follow = true` switches to the desktop when the window opens; otherwise it opens there without disturbing you.

The rules are real Hyprland window rules, installed after yours: their workspace wins, every other effect of your rules still applies. They act when a window opens; `vdm.apply_rules()` (or `hyprctl vdctl apply_rules`) moves the windows already open. `hyprctl vdrules` shows each rule and where it sends windows right now.

### Launching on a desktop

`vdm.exec` starts a command whose windows open on a given desktop, whatever the rules say:

```lua
hl.bind("SUPER + M", function() vdm.exec("thunderbird", { desktop = 4, output = "laptop", follow = true }) end)
hl.bind("SUPER + SHIFT + Return", function() vdm.exec("kitty", { desktop = 3 }) end)
```

Applications that hand the launch to an instance already running (most browsers) open their window in that instance, out of the plugin's reach: use a rule for those.

### Workspace ids in your own rules

`vdm.workspace(desktop, slot)` returns the workspace id of a desktop on a slot (or on a monitor with its own lane), for an ordinary Hyprland rule:

```lua
hl.window_rule({ match = { class = "obs" }, workspace = tostring(vdm.workspace(5, 1)) })
```

## A look for each desktop

Every desktop can have its own layout, gaps, border, decorations and wallpaper. The same fields in `vdm.desktops` are the defaults of all desktops; `vdm.desktop(n, spec)` sets those of desktop `n`:

```lua
vdm.desktops({ count = 5, names = { "Main", "Web", "Code", "Chat", "Media" },
               gaps_out = 10, wallpaper = "~/Pictures/Wallpapers/default.jpg" })

vdm.desktop(3, { layout = "master", layout_opts = { orientation = "left" }, gaps_out = "0 8",
                 wallpaper = "~/Pictures/Wallpapers/code.jpg" })
vdm.desktop(5, { layout = "monocle", border_size = 0, no_rounding = true, no_shadow = true })
```

| Field | What it sets |
|---|---|
| `layout` | `dwindle`, `master`, `scrolling`, `monocle`, or a layout added by another plugin. |
| `layout_opts` | The layout's options, as `hl.workspace_rule` takes them, e.g. `{ orientation = "left" }`. |
| `gaps_in`, `gaps_out` | Pixels, or a string of one to four values like CSS margins (`"0 8"`). |
| `border_size` | Border width in pixels. |
| `no_rounding`, `no_shadow` | Square corners, no shadow. |
| `decorate` | `false`: no decorations. |
| `wallpaper` | An image, see [Wallpapers](#wallpapers). |

They apply on every monitor and win over your `hl.workspace_rule` for the fields they set; a field left unset keeps Hyprland's value. Static monitors get the defaults only.

To try something without editing the file, change a desktop until the next reload:

```lua
hl.bind("SUPER + L", function() vdm.set_properties(vdm.status().groups[1].active, { layout = "scrolling" }) end)
```

or `hyprctl vdctl desktop current set layout=scrolling gaps_out=0,8`, and `hyprctl vdctl desktop current reset` to go back to the configuration. yk-qshell does the same from a desktop's options menu.

## Wallpapers

The plugin does not draw wallpapers: it tells which wallpaper each monitor should show, and something else draws it. There are two ways:

- **A shell that draws them.** yk-qshell draws each desktop's wallpaper itself, with a crossfade when you switch.
- **A script for your wallpaper tool.** [`contrib/wallpaper/vdm-wallpaper.sh`](../contrib/wallpaper/README.md) follows the plugin's `vdm.wallpapers` event and sets the wallpaper with hyprpaper (or swww, awww with a one-line change). Start it after hyprpaper:

```lua
hl.on("hyprland.start", function()
    hl.exec_cmd("hyprpaper")
    hl.exec_cmd("~/.config/hypr/scripts/vdm-wallpaper.sh")
end)
```

Monitors whose desktop declares no wallpaper are left to your wallpaper tool.

## Scratchpads

A scratchpad is a window you summon above the current desktop with a key and hide with the same key: a drop-down terminal, a notes app, a calculator. Unlike Hyprland's special workspaces, which are the same everywhere, **each desktop has its own**: `term` on desktop 3 is a different terminal from `term` on desktop 1, so each project keeps its own shell.

```lua
vdm.scratchpad("term",  { exec = "kitty --class vdm-term" })
vdm.scratchpad("notes", { exec = "obsidian" })

hl.bind("SUPER + grave",         function() vdm.toggle_scratchpad("term") end)
hl.bind("SUPER + N",             function() vdm.toggle_scratchpad("notes") end)
hl.bind("SUPER + SHIFT + grave", function() vdm.move_to_scratchpad("term") end)

-- How the windows look is up to your rules
hl.window_rule({ match = { class = "vdm-term" }, float = true, center = true,
                 size = "monitor_w*0.6 monitor_h*0.5", suppress_event = "maximize" })
```

- `vdm.scratchpad(name, { exec })` declares a scratchpad every desktop has. The name uses `a–z`, `0–9`, `_` and `-`. `exec` is run when you summon an empty scratchpad; without it, the scratchpad is only a place to put windows in.
- `vdm.toggle_scratchpad(name)` shows the current desktop's scratchpad on the focused monitor, hides it if it is shown there, or brings it over from another monitor.
- `vdm.move_to_scratchpad(name)` puts the focused window into it (any window: a video, a chat), or takes it out again if it is already in it.
- Switching desktop hides the scratchpads of the desktop you leave.
- A [session](#sessions) puts the windows back into their scratchpads after a restart.

Use a class of its own for the command (`kitty --class vdm-term`) so that your rules can make it float at the right size. Sizes are written with `monitor_w` and `monitor_h`; `suppress_event = "maximize"` stops applications that remember being maximised from filling the screen.

## Sticky windows

A sticky window stays on every desktop of its monitor: a music player, a video call, a chat you keep an eye on. When the monitor switches desktop, the window comes along. Floating and tiled windows can both be sticky; floating ones are also kept above the tiled ones.

```lua
hl.bind("SUPER + P", function() vdm.toggle_sticky() end)               -- the focused window
vdm.app_rule({ match = { class = "^(Spotify|mpv)$" }, sticky = true }) -- always sticky
```

- `vdm.toggle_sticky(address)` makes the focused window (or the given one) sticky, or ordinary again; an ordinary window again stays on the desktop shown at that moment.
- A rule with `sticky = true` has only `match` and `name`: it decides that the window is sticky, not where it opens. Choose the monitor with your own `hl.window_rule`. Such windows also get the tag `vdm-sticky`, so that your own rules can match them with `match = { tag = "vdm-sticky" }`.
- Moving a sticky window to a desktop, or into a scratchpad, makes it ordinary again.

## Touchpad swipe

```lua
vdm.desktops({ count = 5, swipe = { fingers = 3, distance = 300, invert = false } })
```

A horizontal three-finger swipe switches the desktop of the focused monitor's group, once it covers `distance` pixels. Vertical swipes are left to Hyprland. Remove Hyprland's own workspace gesture with the same fingers (`hl.gesture` for workspaces): it would switch one monitor only.

## Sessions

The plugin remembers its state in `~/.local/state/hyprland-vdm/session.json` and brings it back after a reload of the plugin or a restart of Hyprland:

- the number of desktops and the names given at runtime;
- the desktop each group shows;
- a profile forced by hand, and the lid override;
- the desktop properties set at runtime;
- **where every window was**: after a restart, the next window that opens with the same class and title goes back to the same desktop and monitor, floating position, fullscreen, scratchpad and sticky state included.

The plugin does not start applications: start them as usual at login and they find their place. `hyprctl vdsession` shows what is waiting for a window, and `hyprctl vdctl session forget` drops it. Turn sessions off with `vdm.defaults({ persist = false })`.

## Reacting to the plugin from Lua

The plugin emits Lua events you can handle with `hl.on`:

| Event | Arguments | When |
|---|---|---|
| `vdm.desktop.changed` | `group`, `desktop` | A group showed another desktop. |
| `vdm.profile.applied` | `profile`, `kind` | A profile was applied; `kind` is `exact`, `partial` or `fallback` (then `profile` is empty). |
| `vdm.lid.changed` | `closed` | The lid state the plugin uses changed (with a `lid = true` output). |

```lua
-- What kanshi's exec hooks did
hl.on("vdm.profile.applied", function(profile, kind)
    if profile == "desk" then hl.exec_cmd("~/.config/hypr/scripts/desk-audio.sh") end
end)

-- Quieter notifications on the chat desktop
hl.on("vdm.desktop.changed", function(group, desktop)
    if group == "main" then hl.exec_cmd("makoctl mode " .. (desktop == 4 and "-a dnd" or "-r dnd")) end
end)
```

The query functions return tables: `vdm.status()` (as `vdstatus`), `vdm.windows(desktop)` (as `vdwindows`), `vdm.rules()` (as `vdrules`), `vdm.capture(name)` (the text of `vdprofile capture`).

## Scripts and the command line

Every runtime function is also a `hyprctl` command, handy for scripts, bars and testing:

```sh
hyprctl vdctl switch 3
hyprctl vdctl move 2 follow
hyprctl vdctl exec desktop=4 -- thunderbird
hyprctl vdctl scratchpad toggle term
hyprctl vdctl sticky toggle
hyprctl vdctl desktop current set layout=master
hyprctl -j vdstatus | jq '.groups[] | {name, active}'
```

Programs should use the JSON form (`hyprctl -j vdctl '{"op":"switch","desktop":3}'`) and follow the `vdm.*` events on Hyprland's event socket. All of it is in [ipc.md](ipc.md).

The plugin's notifications (profile applied, windows restored, warnings) are Hyprland notifications by default; `vdm.defaults({ notify_via = "events" })` hands them to a shell that shows them in its own style, and `notify = false` silences the informational ones.

## A complete configuration

A laptop used at home with two identical monitors, at the office with a vertical monitor and on its own. The monitor serials are examples: use the ones `hyprctl vdprofile identify` prints.

```lua
-- … your hl.monitor, input and general settings come first …

hl.plugin.load("/usr/lib/hyprland-vdm/libhyprland-vdm.so")

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm

    -- General behaviour
    vdm.defaults({
        extra = { action = "extend", placement = "right" },
        notify = true,
        notify_via = "hyprland",
    })

    -- Desktops, with their defaults
    vdm.desktops({
        min = 4, max = 9, dynamic = { spare = 1 },
        names = { "Main", "Web", "Code", "Chat" },
        back_and_forth = true,
        swipe = { fingers = 3 },
        gaps_out = 10,
        wallpaper = "~/Pictures/Wallpapers/default.jpg",
    })
    vdm.desktop(3, { layout = "master", layout_opts = { orientation = "left" },
                     wallpaper = "~/Pictures/Wallpapers/code.jpg" })
    vdm.desktop(4, { layout = "scrolling" })

    -- Monitors
    vdm.output("laptop",      { connector = "eDP-1", mode = "1920x1200@60", scale = 1.25, lid = true })
    vdm.output("home_left",   { make = "Example", model = "EX27Q", serial = "SN0001", mode = "2560x1440@60" })
    vdm.output("home_right",  { make = "Example", model = "EX27Q", serial = "SN0002", mode = "2560x1440@60" })
    vdm.output("office_wide", { make = "Example", model = "EX34W", serial = "SN0003", mode = "3440x1440@100" })
    vdm.output("office_tall", { make = "Example", model = "EX24", serial = "SN0004", transform = 1 })

    -- Desks
    vdm.profile("home", {
        outputs = {
            { output = "home_left",  position = "0x0" },
            { output = "home_right", position = "2560x0" },
            { output = "laptop",     disabled = true },
        },
        extra = { action = "mirror", mirror_of = "home_left" },
    })
    vdm.profile("office", { outputs = {
        { output = "office_wide", position = "0x0" },
        { output = "office_tall", position = "3440x0", group = "side" },
        { output = "laptop",      position = "4520x400", static = true },
    } })
    vdm.profile("alone", { outputs = { { output = "laptop", position = "0x0" } } })

    -- Applications
    vdm.app_rule({ match = { class = "firefox" },     desktop = 2 })
    vdm.app_rule({ match = { class = "thunderbird" }, desktop = 4, output = "laptop" })
    vdm.app_rule({ match = { class = "^(Spotify|mpv)$" }, sticky = true })

    -- Scratchpads
    vdm.scratchpad("term", { exec = "kitty --class vdm-term" })
    hl.window_rule({ match = { class = "vdm-term" }, float = true, center = true,
                     size = "monitor_w*0.6 monitor_h*0.5", suppress_event = "maximize" })

    -- Keybinds
    for i = 1, 9 do
        hl.bind("SUPER + " .. i,         function() vdm.switch(i) end)
        hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end)
    end
    hl.bind("SUPER + CTRL + right",  function() vdm.switch("next") end)
    hl.bind("SUPER + CTRL + left",   function() vdm.switch("prev") end)
    hl.bind("SUPER + ALT + right",   function() vdm.switch("next", { group = "side" }) end)
    hl.bind("SUPER + ALT + left",    function() vdm.switch("prev", { group = "side" }) end)
    hl.bind("SUPER + grave",         function() vdm.toggle_scratchpad("term") end)
    hl.bind("SUPER + SHIFT + grave", function() vdm.move_to_scratchpad("term") end)
    hl.bind("SUPER + P",             function() vdm.toggle_sticky() end)
    hl.bind("SUPER + CTRL + W",      function() vdm.destroy() end)

    -- Hooks
    hl.on("vdm.profile.applied", function(profile, kind)
        hl.exec_cmd("notify-send 'Desk' '" .. (profile ~= "" and profile or kind) .. "'")
    end)
end
```

## Lua functions at a glance

**Configuration functions**, only in the configuration file:

| Function | Does |
|---|---|
| `vdm.desktops(spec)` | Number, names and behaviour of the desktops, and their default properties. Once. |
| `vdm.desktop(n, spec)` | Properties of desktop `n`. Once per desktop, after `vdm.desktops`. |
| `vdm.defaults(spec)` | Extras, hot-plug delay, notifications, restore, sessions. Once. |
| `vdm.output(name, spec)` | Declares a monitor. |
| `vdm.profile(name, spec)` | Declares a desk. |
| `vdm.app_rule(spec)` | Opens matching windows on a desktop, or makes them sticky. |
| `vdm.scratchpad(name, spec)` | Declares a scratchpad every desktop has. |

**Runtime functions**, in keybinds and event handlers:

| Function | Does |
|---|---|
| `vdm.switch(target, { group \| output })` | Show a desktop: a number, `"next"`, `"prev"`, `"last"`. |
| `vdm.move_window(desktop, { window, slot \| output, x, y, follow })` | Move a window to a desktop. |
| `vdm.focus_window(address)` | Focus a window, switching to its desktop. |
| `vdm.swap_windows(a, b)` | Exchange two tiled windows. |
| `vdm.create(name)` | Add a desktop; returns its number. |
| `vdm.destroy(desktop)` | Remove a desktop (`"current"` or none: the current one). |
| `vdm.rename(desktop, name)` | Rename a desktop until the next reload. |
| `vdm.set_properties(desktop, spec)` | Change a desktop's look until the next reload. |
| `vdm.reset_properties(desktop, fields)` | Back to the configured look (all fields, or those listed). |
| `vdm.toggle_scratchpad(name)` | Show or hide the current desktop's scratchpad. |
| `vdm.move_to_scratchpad(name, address)` | Put a window into the scratchpad, or take it out. |
| `vdm.toggle_sticky(address)` | Make a window sticky, or ordinary again. |
| `vdm.exec(command, { desktop, slot \| output \| group, follow })` | Launch a command on a desktop. |
| `vdm.apply_rules(address)` | Apply the application rules to open windows. |
| `vdm.use_profile(name)` | Force a profile; `"auto"` to choose automatically. |
| `vdm.lid(state)` | `"closed"`, `"open"` or `"auto"`. |
| `vdm.layout(action)` | `"edit"` or `"cancel"` the arrangement by hand. |
| `vdm.session(action)` | `"save"` now, or `"forget"` the places waiting. |
| `vdm.status()`, `vdm.windows(desktop)`, `vdm.rules()`, `vdm.capture(name)` | Read the state (tables; `capture` returns text). |

**Both phases:** `vdm.workspace(desktop, slot_or_output)` returns a workspace id.

Arguments named `address` are optional where it makes sense: without them, the focused window. A failing runtime function raises a Lua error with the reason, which Hyprland logs.

## Trying a configuration safely

A mistake in the plugin section is reported in the error overlay and the previous configuration stays, so trying things in your own session is usually fine. To try something bigger (a new set of profiles, the plugin built from source, a change of the code) without any risk for the session you work in, run it in a **nested Hyprland**: a second Hyprland inside a window, with three outputs of its own. It needs a checkout of the repository:

```sh
git clone https://github.com/DavBoot01/hyprland-vdm && cd hyprland-vdm
just build

# The declarations to try, in a file that starts with `local vdm = ...`
export VDM_TEST_EXTRA=~/vdm-try.lua
export XDG_STATE_HOME=$(mktemp -d)   # a session file of its own
source dbg/run_nested.sh -p          # every hyprctl in this terminal now talks to the nested instance

hyprctl configerrors
hyprctl vdstatus
source dbg/run_nested.sh -d          # close it
```

In the nested instance the keybinds use ALT instead of SUPER, the outputs are `WAYLAND-1` to `WAYLAND-3` and can only be declared by `connector`, and the lid is simulated with `hyprctl vdctl lid closed`. Everything about it, with an example file, is in [testing.md](testing.md#a-nested-hyprland-session).

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `attempt to index a nil value` on the first pass | Plugin code outside `if hl.plugin.vdm then`. |
| `configuration function, call it from the configuration file` | A configuration function inside a keybind or handler. |
| Monitors jump back after you arrange them | kanshi, nwg-displays or wdisplays is still running and fights the plugin; or use `hyprctl vdctl layout edit` while arranging. |
| A monitor is not where its profile puts it (warning) | An `hl.monitor` rule for it after the plugin section, or another tool changing monitors. |
| `SUPER + 1` shows desktop 1 on one monitor only | An old `workspace 1` bind is still there, or `sync_external = false`. |
| A swipe moves a single monitor | Hyprland's own workspace gesture with the same fingers. |
| A rule's window opens elsewhere | `hyprctl vdrules` shows where each rule sends windows now; the target monitor may be disconnected. Browsers already running ignore `vdm.exec`. |
| A window opens on an old desktop after a restart | A session place took it: `hyprctl vdsession`, then `hyprctl vdctl session forget`. |
| The plugin does not load after a Hyprland update | It must be rebuilt for each Hyprland version: `hyprpm update`, or rebuild the package. |

`hyprctl vdstatus`, `hyprctl vdprofile` and `hyprctl vdwindows` show what the plugin thinks; the plugin's warnings carry a code (`unknown_output`, `rule_conflict`, …) listed in [ipc.md](ipc.md#notifications).
