# Client interface

This is the reference for applications that talk to hyprland-vdm: shells such as yk-qshell, bars and scripts. It covers commands, queries, events and how to keep a client in sync. The concepts (desktops, slots, groups, lanes) are explained in [design.md](design.md).

> **Status.** The interface (API version 1) is complete.

## Contents

- [Channels](#channels)
- [Keeping a client in sync](#keeping-a-client-in-sync)
- [Commands](#commands)
- [Queries](#queries)
- [Events](#events)
- [Notifications](#notifications)
- [Lua functions](#lua-functions)
- [Versioning and schemas](#versioning-and-schemas)
- [Examples](#examples)
- [Removed commands](#removed-commands)

## Channels

The plugin uses only Hyprland's own channels: no sockets of its own, no D-Bus, no files.

| Channel | Direction | Used for |
|---|---|---|
| Lua (`hl.plugin.vdm`) | configuration → plugin | Declarations and keybinds |
| socket1 (`.socket.sock`, hyprctl) | client → plugin → client | Commands and queries, request and response |
| socket2 (`.socket2.sock`) | plugin → clients | Events, one line each |
| Notifications | plugin → user | Hyprland notifications and/or `vdm.notice` events |

Both sockets live in `$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/`. Every runtime operation is available both as a Lua function and as a command, with the same behaviour.

## Keeping a client in sync

Every event and every query carries a sequence number, `seq`, which starts at 1 when the plugin loads and grows by one for every event. A query reflects exactly the state after the event with its `seq`. A client therefore:

1. connects to socket2 first;
2. queries `vdstatus` (the snapshot) and remembers its `seq`;
3. ignores events with `seq` not greater than the snapshot's, applies the event with `seq` one higher than the last, and takes a new snapshot when it sees a gap or a `vdm.ready` event.

yk-qshell already uses this snapshot-plus-stream pattern for its other services.

```mermaid
sequenceDiagram
    participant C as Client (yk-qshell)
    participant S1 as socket1
    participant P as hyprland-vdm
    participant S2 as socket2
    C->>S2: connect and listen (Hyprland.rawEvent)
    C->>S1: j/vdstatus
    S1->>P: vdstatus
    P-->>C: snapshot, seq = 41
    P-)S2: vdm.desktop, seq 41
    S2-)C: discarded (seq ≤ 41)
    C->>S1: j/vdctl switch 3 output=DP-2
    P-->>C: ok
    P-)S2: vdm.desktop, seq 42
    S2-)C: applied (seq = last + 1)
    alt seq > last + 1, or vdm.ready
        C->>S1: j/vdstatus (new snapshot)
    end
```

*Subscribe first, then take the snapshot, then apply events.*

## Commands

A request is one line written to socket1; Hyprland answers and closes the connection. The prefix `j/` (or `hyprctl -j`) selects JSON output, and `hyprctl --batch` sends several requests at once: they run in order, but a batch is not atomic.

| Command | Does |
|---|---|
| `vdctl switch <n\|next\|prev\|last> [group=<g>\|output=<o>]` | Switch a group to a desktop; `last` is the desktop it showed before (*from v0.6*). With `desktops.back_and_forth`, a number equal to the shown desktop goes to the previous one. |
| `vdctl move <n> [window=<address>] [slot=<i>\|output=<o>] [x=<px> y=<px>] [follow]` | Move a window to a desktop. |
| `vdctl rename <n> <name…>` | Rename a desktop; the name is the rest of the line. |
| `vdctl profile <name\|auto>` | Force a monitor profile, or go back to automatic selection. |
| `vdctl focus window=<address>` | Focus a window, switching its group to its desktop if needed. |
| `vdctl swap window=<address> with=<address>` | Exchange two tiled windows. |
| `vdctl exec [desktop=<n>] [slot=<i>\|output=<o>\|group=<g>] [follow] [--] <command…>` | Run a command (with `/bin/sh -c`) whose windows open on the desktop; without `desktop`, the one the target's group shows; without a target, the focused output. |
| `vdctl apply_rules [window=<address>]` | Move open windows (all, or one) to the workspace of the application rule they match. |
| `vdctl create [<name…>]` | Add a desktop at the end, optionally named (the rest of the line); answers with its number (*from v0.5*). |
| `vdctl destroy [<n>\|current]` | Remove a desktop, by default the active desktop of the focused output's group; its windows go to the previous desktop and the following desktops are renumbered (*from v0.5*). |
| `vdctl lid <closed\|open\|auto>` | Override the lid state, or follow the lid switch again; `not_applicable` without an output declared with `lid = true` (*from v0.6*). Never queued. |
| `vdctl session <save\|forget>` | `save` writes the session file now; `forget` drops the places still waiting for a window; `not_applicable` with `persist = false` or when another Hyprland instance owns the file (*from v0.7*). Never queued. |
| `vdctl layout <edit\|cancel>` | `edit` suspends the plugin's handling of the displays while they are arranged by hand with other tools (no selection, `vdctl profile` refused, no override warning); `cancel` ends it and puts the outputs back to the profile (`not_applicable` when not editing). A configuration reload ends it too, and a change of the connected displays or of the lid cancels it. `edit` is `not_applicable` without output or profile declarations. See [Capturing a layout](configuration.md#capturing-a-layout) (*from v0.8*). Never queued. |
| `vdctl desktop <n\|current> set <field>=<value>…` | Set [properties](configuration.md#desktop-properties) of a desktop until the next reload: `layout`, `layout_opts.<name>`, `gaps_in`, `gaps_out` (one to four values separated by commas, `0,8`), `border_size`, `no_rounding`, `no_shadow`, `decorate` (`true` or `false`), `wallpaper`. Its workspaces on every lane change at once (*from v0.9*). |
| `vdctl desktop <n\|current> reset [<field>…]` | Drop the fields set at runtime, all of them without a field: the configured values apply again (*from v0.9*). |
| `vdctl scratchpad toggle <name>` | Summon the current desktop's [scratchpad](configuration.md#scratchpads) on the focused output (running its command when it is empty), bring it there from another output, or dismiss it (*from v0.10*). |
| `vdctl scratchpad move <name> [window=<address>]` | Put the focused window, or the one given, into the current desktop's scratchpad and show it on the focused output; one already in it goes back to the current desktop on the focused output, and the scratchpad closes when it is left empty (*from v0.10*). |
| `vdctl sticky <on\|off\|toggle> [window=<address>]` | Put the focused window, or the one given, on every desktop of its output ([sticky](configuration.md#sticky-windows)), or make it ordinary again; `not_applicable` for a window on a special workspace (*from v0.11*). |
| `vdctl <json>` | Any of the above as a JSON object. |
| `vdstatus` | Snapshot of the plugin state. |
| `vdwindows [n]` | Desktops with their outputs and window geometry. |
| `vdprofile [identify\|capture <name>]` | Connected outputs, selected profile and slots; `identify` prints a `vdm.output(...)` line for each display; `capture` prints the profile `<name>` for the displays as they are now (*from v0.8*). |
| `vdrules` | Application rules and where each one places windows now. |
| `vdsession` | The session file and the places waiting for a window (*from v0.7*). |

`<o>` is a connector name (`DP-2`) or an output declaration name (`work_1`). `<address>` is a window address as Hyprland prints it (`0x55d1c2a0b3f0`), with or without `0x` (Hyprland's own socket2 events print it without). Without `window=` the focused window is used. The behaviour of each operation is described in [design.md](design.md#switching).

In `exec`, the command is the rest of the line from its first word that is not an option; put `--` before it when it starts with `follow` or an option-like word. hyprctl reads `--long` options as its own unless they come after `--`: `hyprctl vdctl exec desktop=2 -- kitty --class notes`.

Programs should use the JSON form, which has no quoting issues. The object has an `op` field (`switch`, `move`, `rename`, `profile`, `focus`, `swap`, `exec`, `apply_rules`, `create`, `destroy`, `lid`, `session`, `layout`, `desktop`, `scratchpad`, `sticky`) and the same parameters as the word form (`exec` takes the command in `command`, `lid` its state in `state`, `session` and `layout` their action in `action`; `desktop` takes either `set`, an object of properties, or `reset`, an array of field names; `scratchpad` takes `action`, `name` and `window`; `sticky` takes `action` and `window`):

```sh
hyprctl -j vdctl '{"op":"move","desktop":3,"window":"0x55d1c2a0b3f0","output":"DP-2","follow":false}'
hyprctl -j vdctl '{"op":"desktop","desktop":"current","set":{"layout":"master","layout_opts":{"orientation":"left"},"gaps_out":"0 8"}}'
```

`group` and `output` exclude each other, as do `slot` and `output` (in `exec`, `slot`, `output` and `group`); `x` and `y` go together.

### Answers and errors

On success `vdctl` answers `ok`, or in JSON `{"ok": true, "seq": N}`, where `N` is the `seq` of the last event the command produced (or the current one if it produced none). `create` answers `ok <n>`, or `{"ok": true, "seq": N, "desktop": n}`, with the number of the desktop it added.

Errors are `error: <message>` in text and `{"error": "<message>", "code": "<code>"}` in JSON. A failed command changes nothing.

| Code | When |
|---|---|
| `bad_argument` | Malformed or missing argument. |
| `not_found` | Unknown window, output, desktop or profile; an `exec` target with no managed slot now. |
| `not_applicable` | The target exists but the operation does not apply: an output that is disabled, mirroring, static or unmanaged; a floating window in `swap`; a profile whose outputs are not all connected; `apply_rules` on a window no rule matches; `exec` without a target while the focused output is not managed; `create` at `max` or with `dynamic`, `destroy` at `min` or of a spare desktop (v0.5). |
| `not_ready` | The plugin has not completed its first setup yet (no output connected), or the command queue is full. |
| `internal` | Unexpected failure inside the plugin. |

### Commands during transitions

While the plugin's state is changing (outputs connected or disconnected and the plugin not caught up yet, including the hot-plug debounce), commands that change state are queued and run in arrival order as soon as the transition ends, against the new state. The answer is sent at once, after the arguments are checked: `{"ok": true, "queued": true, "seq": N}`. If a queued command then fails, the failure is logged and reported as a `vdm.notice` at error level with the error `code`. The queue holds up to 32 commands; beyond that commands fail with `not_ready`. Lua runtime functions follow the same rule. Queries are never queued: they answer with the last consistent state.

Before the first setup (no output connected yet), commands that change state fail with `not_ready` and queries answer with an empty state.

## Queries

Every JSON query answer contains `api` (the [API version](#versioning-and-schemas)) and `seq`.

### vdstatus

State of desktops, groups, slots and profile (also `vdm.status()` in Lua):

```json
{
  "api": 1,
  "seq": 41,
  "count": 5,
  "min": 5,
  "max": 5,
  "dynamic": null,
  "stride": 100,
  "max_slots": 4,
  "profile": { "name": "work", "kind": "exact", "forced": false },
  "desktops": [
    { "index": 1, "name": "Main", "properties": { "wallpaper": "/home/u/Pictures/main.jpg" }, "runtime": [] },
    { "index": 2, "name": "Web", "properties": { "layout": "master", "gaps_out": [0, 8, 0, 8], "wallpaper": "/home/u/Pictures/web.jpg" }, "runtime": ["layout"] }
  ],
  "groups": [ { "name": "main", "active": 2, "previous": 1, "slots": [0, 1] } ],
  "slots": [
    { "slot": 0, "connector": "DP-2", "output": "work_1", "group": "main", "static": false, "binding": "slot", "lane": 0, "workspace": 2, "geometry": { "x": 0, "y": 0, "w": 2560, "h": 1440, "scale": 1.0, "transform": 0 }, "wallpaper": "/home/u/Pictures/web.jpg" },
    { "slot": 2, "connector": "eDP-1", "output": "embedded", "group": null, "static": true, "binding": "slot", "lane": 2, "workspace": 201, "geometry": { "x": 5120, "y": 0, "w": 1536, "h": 960, "scale": 1.25, "transform": 0 }, "wallpaper": null }
  ],
  "reserved": [ { "lane": 0, "from": 1, "to": 5 }, { "lane": 1, "from": 101, "to": 105 } ],
  "lid": { "output": "embedded", "closed": false, "source": "acpi" }
}
```

- `geometry` is the output's position and size in logical pixels (after scale and transform), in Hyprland's layout coordinates.
- `count` is the number of desktops now; `min` and `max` bound it (both equal `count` when the number is fixed), and `dynamic` is `{"spare", "shrink_delay_ms"}` or `null` (*from v0.5*). `reserved` reaches `max`: ids the plugin may use for desktops that do not exist yet.
- `count`, `stride` and `max_slots` let a client map any workspace id seen in Hyprland's own events to a desktop (`id mod stride`) and a lane (`id div stride`) without further queries.
- Without monitor profiles declared, every slot is in group `main`, `profile.kind` is `fallback` and `output` is `null`.
- *From v0.6:* `groups[].previous` is the desktop the group showed before its last change (the target of `switch last`), or `null`. `lid` is `null` without an output declared with `lid = true`; otherwise its declaration name, whether the plugin counts the lid as `closed`, and the `source` of that state: `device` (the lid switch), `acpi` (read at load) or `manual` (`vdctl lid`).
- *From v0.9:* `desktops[].properties` are the desktop's [properties](configuration.md#desktop-properties) that are set, runtime over configured over defaults (gaps as `[top, right, bottom, left]`, layout options as strings); `desktops[].runtime` names the fields set at runtime. `slots[].wallpaper` is the wallpaper of the desktop the slot shows (the defaults' for a static slot), or `null`.
- *From v0.10:* `scratchpads` lists the scratchpads declared with `vdm.scratchpad`, `[{name, exec}]` (`exec` `null` without a command); `desktops[].scratchpads` the desktop's scratchpads that have windows, `[{name, windows}]` (the number of windows); `slots[].scratchpad` the plugin's scratchpad open on the output, `{desktop, name}`, or `null`.
- *From v0.11:* `sticky` lists the [sticky windows](configuration.md#sticky-windows), `[{address, connector}]` (the output each one follows).

### vdwindows

For one desktop, or all, the workspace of every slot with its windows (also `vdm.windows()` in Lua). It carries what a window-management view needs to draw desktops as rectangles with their windows inside:

```json
{
  "api": 1,
  "seq": 57,
  "desktops": [
    {
      "index": 2,
      "name": "Web",
      "slots": [
        {
          "slot": 0,
          "connector": "DP-2",
          "group": "main",
          "static": false,
          "workspace": 2,
          "active": true,
          "output": { "w": 2560, "h": 1440, "scale": 1.0, "reserved": { "top": 32, "right": 0, "bottom": 0, "left": 0 } },
          "windows": [
            { "address": "0x55d1c2a0b3f0", "class": "firefox", "title": "Mozilla Firefox", "x": 8, "y": 40, "w": 1268, "h": 1392, "floating": false, "fullscreen": "none", "pinned": false, "group": null, "focus": 0, "home": null }
          ]
        }
      ]
    }
  ]
}
```

- Window positions are relative to the output's top-left corner, in logical pixels. Hidden workspaces report the geometry their windows will have when shown.
- `fullscreen` is `none`, `maximized` or `fullscreen`; `group` lists the addresses of the window's group (Hyprland window groups, not desktop groups) or is `null`; `focus` is the position in Hyprland's focus history (0 = most recent).
- `home` (*from v0.6*) is the display the window goes back to when it gets a slot again (declaration name, make/model/serial, or connector), or `null`: see [Docking](configuration.md#docking).
- Static slots appear under desktop 1 only. Windows on unmanaged workspaces are not listed.
- *From v0.10:* `desktops[].scratchpads` lists the desktop's [scratchpads](configuration.md#scratchpads) that have windows: `name`, `open` (the connector it is open on, or `null`) and `windows`, positioned relative to the output they are on.
- *From v0.11:* `sticky` is `true` for a [sticky window](configuration.md#sticky-windows), listed on the desktop where it is now (it is on every desktop of its output).
- Addresses are the values `hyprctl clients` prints, so clients can match them with Hyprland's own objects. In Quickshell the same window is a `HyprlandToplevel`, which `ScreencopyView` can draw for live previews: images never go through the plugin.

### vdprofile

The connected displays and the selected profile, for checking a monitor configuration. For every display: connector, `make`, `model`, `serial`, `enabled`, the `declaration` it was recognised as (`null` for unknown displays), whether it is an `extra` output, and the planned `mode`, `scale`, `position` and `mirror_of`; managed displays also report their `slot`, `group` (`null` when static) and `static`. `profile` is `null` when no output or profile is declared. `profiles` lists every declared profile in declaration order, each with `applicable`: whether every output it lists is connected, which is what forcing it with `vdctl profile <name>` needs (since v0.4.1). `warnings` lists identity ties and twins. *From v0.6* the lid output carries `"lid_closed": true` while the lid keeps it out of the selection.

*From v0.8* `editing` is `true` while the displays are arranged by hand (`vdctl layout edit`).

`vdprofile identify` prints one `vdm.output(...)` line per connected display, ready to paste into `hyprland.lua`: EDID fields when the display reports them, its connector otherwise, named after its declaration or its connector. In JSON: `{"lines": [...]}`.

`vdprofile capture <name>` (*from v0.8*) prints, ready to paste, a `vdm.output(...)` line for every display no declaration recognises and a `vdm.profile(<name>, …)` block for the displays as they are now: positions, the settings that differ from the declarations, disabled and mirroring outputs, slots from left to right. Warnings come first as `-- warning:` comment lines. In JSON: `{"lines": [...], "warnings": [...]}`. What it prints is described in [design.md](design.md#what-is-captured).

### vdrules

The application rules declared with `vdm.app_rule`, in declaration order (*from v0.4*). For every rule: `name`, `match` (property → value, as strings), `desktop`, `target` (`kind` `focused`, `slot`, `output` or `group`, with its `value`), `follow`, and where the rule places windows now: `workspace` and `output` (`null` while suspended, when the rule has no target and the focused output is not managed), `fallback` (the target has no managed slot, the first slot of group `main` is used), `desktop_fallback` (*from v0.5*: the rule's desktop does not exist yet, the last desktop is used until it does) and `error` (why Hyprland refused the rule, else `null`). *From v0.11* `sticky` is `true` for a rule that makes windows [sticky](configuration.md#sticky-windows): its `desktop`, `workspace` and `output` are `null`.

### vdsession

The session (*from v0.7*, see [configuration.md](configuration.md#sessions)), or `"session": null` with `persist = false`. `file` is the path the plugin uses, `writable` is `false` when another Hyprland instance owns it, `saved_at` is when this instance last wrote it (milliseconds since the epoch, `null` before), and `restored` says how the plugin started: `restart`, `reload` or `null` (nothing to restore). `pending` lists the places waiting for a window, in the order they are taken: `class`, initial `title`, `desktop`, the `display` identity, and where a window taking it would go now: `workspace` and `output` (`null` before the first setup), with `away` when its display has no slot and the place uses group `main`; a window that was in a scratchpad has its `scratchpad` (*from v0.10*), and a sticky one `sticky: true` (*from v0.11*).

```json
{ "api": 1, "seq": 12, "session": { "file": "/home/u/.local/state/hyprland-vdm/session.json", "writable": true, "saved_at": 1796323753000, "restored": "restart",
  "pending": [ { "class": "kitty", "title": "~/code", "desktop": 3, "display": "home_2", "workspace": 103, "output": "DP-2", "away": false } ] } }
```

`vdstatus` carries a summary in `session` (*from v0.7*): `file`, `saved_at` and the number of places `pending`, or `null` with `persist = false`.

## Events

Each event is one line on socket2: `vdm.<topic>>>` followed by a compact JSON object of at most 4 KiB. Every object carries `v` (the API version) and `seq`.

| Event | Emitted when | Payload besides `v` and `seq` |
|---|---|---|
| `vdm.ready` | Setup or configuration reload completed | `version` (plugin version) |
| `vdm.unloading` | The plugin is about to unload | — |
| `vdm.desktop` | A group changed desktop | `group`, `desktop`, `previous`, `cause` (`plugin`; `external` for a [native change](design.md#native-workspace-changes); `renumber` when a `destroy` gave the same windows another number, *from v0.5*). Treat an unknown cause like `plugin`. |
| `vdm.desktops` | Desktop names or count changed; *from v0.9* also a desktop's properties at runtime | `desktops` (`[{index, name}]`); *from v0.5* `count`, `cause` (`config`, `rename`, `create`, `destroy`, `spare`; `properties` *from v0.9*) and `desktop` (the desktop created, destroyed, renamed or whose properties changed, else `null`) |
| `vdm.layout` | Slots, groups or output geometry changed | — (query `vdstatus`) |
| `vdm.profile` | A profile selection was applied; *from v0.8* also when the editing of the layout starts or ends | `name`, `kind`, `forced`, `editing` (*from v0.8*) |
| `vdm.windows` | Windows on managed workspaces changed | `workspaces` (ids touched) |
| `vdm.notice` | A notification is issued and `notify_via` includes `events` | `level`, `code`, `message` |
| `vdm.lid` | The lid state the plugin uses changed, with an output declared with `lid = true` (*from v0.6*) | `closed`, `source` (`device`, `acpi`, `manual`) |
| `vdm.scratchpad` | A scratchpad of the plugin opened or closed on an output (*from v0.10*); a move is a close on one output and an open on the other | `desktop`, `name`, `connector`, `open`, `cause`: `toggle`, `move`, `switch`, `destroy`, or `native` (a special workspace toggled by Hyprland's own dispatchers) |
| `vdm.sticky` | A window became sticky or ordinary again (*from v0.11*) | `address`, `sticky`, `connector` (the output it follows; `null` when it closed), `cause`: `toggle` (`vdctl sticky`, `toggle_sticky`), `rule`, `move` (moved to a desktop), `scratchpad` (moved into a special workspace), `session`, `closed`. |
| `vdm.wallpapers` | The wallpaper of at least one output changed (a switch, a desktop's wallpaper, the slots), and once after the plugin loads (*from v0.9*) | `outputs`: every managed output, `[{connector, output, desktop, wallpaper}]`; `desktop` is `null` for a static slot, `wallpaper` `null` when none is declared. See [contrib/wallpaper](../contrib/wallpaper/README.md). |
| `vdm.session` | The plugin restored a session, or the places waiting for a window changed (*from v0.7; for the places waiting from v0.7.1*) | `restored` (`restart`, `reload`; `null` when a place was taken or the places were forgotten), `pending` (places waiting) |

Example:

```text
vdm.desktop>>{"v":1,"seq":42,"group":"main","desktop":3,"previous":2,"cause":"plugin"}
```

- One action produces one event per topic it affects (e.g. one `vdm.desktop` per group switched). Actions that change nothing produce no event.
- `vdm.windows` is debounced by 50 ms. It is emitted when a window opens, closes, moves between workspaces, or changes floating, fullscreen or group state on a managed workspace, and when a layout change moves windows. It only means "query again" and carries no window data.
- Interactive move and resize do not reliably produce `vdm.windows`, because Hyprland 0.57 has no event for them. A client showing live geometry should query `vdwindows` again while it is visible and after the user releases the pointer.
- Lua configurations receive events with scalar arguments, emitted together with the socket2 ones: `vdm.desktop.changed(group, desktop)`, `vdm.profile.applied(profile, kind)`, where `profile` is empty in fallback, and *from v0.6* `vdm.lid.changed(closed)`.

## Notifications

`vdm.defaults{ notify_via = … }` decides who shows the plugin's notifications:

| `notify_via` | Effect |
|---|---|
| `hyprland` (default) | Hyprland notifications only. |
| `events` | `vdm.notice` events only: the client (e.g. yk-qshell) shows them in its own style. |
| `both` | Both. |

Notifications have three levels (info, warn, error). Desktop changes are notified only when `desktops.notify` is on, profile changes follow `defaults.notify`, and warnings and errors are always issued, but the same one at most once every 10 seconds. Every notification has a stable `code` (e.g. `profile_applied`, `rule_conflict`, `unknown_output`) that clients can use to filter or translate it. *From v0.6* windows going back to their display are notified as `windows_restored` (info, following `defaults.notify`), and the profile notification says when the lid is closed. *From v0.7* a restored session is notified as `session_restored` (info, following `defaults.notify`), a session file that cannot be used as `session_ignored` (warning) and a failed write as `session_not_written` (error). *From v0.8* the editing of the layout is notified as `layout_editing` (info, following `defaults.notify`) and its cancellation by a change of the connected displays or of the lid as `layout_edit_cancelled` (info, always).

## Lua functions

Configuration functions (`vdm.output`, `vdm.profile`, `vdm.defaults`, `vdm.desktops`, `vdm.desktop`, `vdm.app_rule`, `vdm.scratchpad`, see [configuration.md](configuration.md)) work only while the configuration is being parsed; runtime functions only outside it. Calling a function in the wrong phase or with invalid arguments raises a Lua error naming the function.

| Function | When | Does |
|---|---|---|
| `vdm.workspace(desktop, target)` | always | Workspace id of a desktop on a slot index or an output with its own lane; in the configuration it uses the `vdm.desktops` declared before it. Accepts `1 … max`, also desktops that do not exist yet. |
| `vdm.switch(target, opts)` | runtime | `target`: desktop number, `"next"`, `"prev"` or `"last"` (*from v0.6*); `opts.group` or `opts.output`. |
| `vdm.move_window(desktop, opts)` | runtime | `opts.window`, `opts.slot` or `opts.output`, `opts.x` and `opts.y`, `opts.follow`. |
| `vdm.rename(desktop, name)` | runtime | Rename a desktop until the next reload. |
| `vdm.create(name)` | runtime | As `vdctl create`; `name` is optional. Returns the new desktop's number (`nil` when queued). *From v0.5.* |
| `vdm.destroy(desktop)` | runtime | As `vdctl destroy`; `desktop` is a number, `"current"` or omitted. *From v0.5.* |
| `vdm.use_profile(name)` | runtime | Force a profile; `"auto"` goes back to automatic selection. |
| `vdm.lid(state)` | runtime | As `vdctl lid`: `"closed"`, `"open"` or `"auto"`. *From v0.6.* |
| `vdm.session(action)` | runtime | As `vdctl session`: `"save"` or `"forget"`. *From v0.7.* |
| `vdm.layout(action)` | runtime | As `vdctl layout`: `"edit"` or `"cancel"`. *From v0.8.* |
| `vdm.capture(name)` | runtime | As `vdprofile capture`: returns the text. *From v0.8.* |
| `vdm.set_properties(desktop, spec)` | runtime | As `vdctl desktop <n> set`: `spec` has the fields of `vdm.desktop`. *From v0.9.* |
| `vdm.reset_properties(desktop, fields)` | runtime | As `vdctl desktop <n> reset`: `fields` is a list of field names, optional. *From v0.9.* |
| `vdm.toggle_scratchpad(name)` | runtime | As `vdctl scratchpad toggle`. *From v0.10.* |
| `vdm.move_to_scratchpad(name, address)` | runtime | As `vdctl scratchpad move`; `address` is optional. *From v0.10.* |
| `vdm.toggle_sticky(address)` | runtime | As `vdctl sticky toggle`; `address` is optional. *From v0.11.* |
| `vdm.focus_window(address)` | runtime | As `vdctl focus`. |
| `vdm.swap_windows(a, b)` | runtime | As `vdctl swap`. |
| `vdm.exec(command, opts)` | runtime | As `vdctl exec`: `opts.desktop`, `opts.slot`, `opts.output` or `opts.group`, `opts.follow`. |
| `vdm.apply_rules(address)` | runtime | As `vdctl apply_rules`; `address` is optional. |
| `vdm.rules()` | runtime | Same content as `vdrules`. |
| `vdm.status()` | runtime | Same content as `vdstatus`. |
| `vdm.windows(desktop)` | runtime | Same content as `vdwindows`; `desktop` is optional. |

Runtime functions can be used directly in `hl.bind` callbacks:

```lua
if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    for i = 1, 5 do
        hl.bind("SUPER + " .. i,         function() vdm.switch(i) end)
        hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end)
    end
    hl.bind("SUPER + CTRL + right", function() vdm.switch("next") end)
    hl.bind("SUPER + CTRL + left",  function() vdm.switch("prev") end)
    hl.bind("SUPER + ALT + right",  function() vdm.switch("next", { group = "side" }) end)
end
```

Since `hyprctl dispatch` evaluates Lua in Hyprland 0.57, a client could also call these functions through it (e.g. Quickshell's `Hyprland.dispatch("hl.plugin.vdm.switch(2)")`). That path is not part of the interface and may break: clients should use `vdctl`.

## Versioning and schemas

The interface (commands, query answers, event names and payloads) has an API version: `api` in queries, `v` in events, currently 1.

- Within one API version only additions happen: new fields, events, operations and error codes. Removing something or changing its meaning means a new version.
- Clients ignore fields and `vdm.*` events they do not know.
- The JSON schemas in [`schema/`](schema/) are part of the interface: `vdctl` (the JSON command form), `response` (command answers), `vdstatus`, `vdwindows`, `vdrules`, `vdsession` (*from v0.7*), `vdprofile` (*from v0.8*, with `identify` and `capture`) and `events`. The smoke test validates the plugin's answers and events against them, and every change to the interface updates them together with this document.

## Examples

### Quickshell

A singleton for yk-qshell: events from `Hyprland.rawEvent`, commands and queries through `hyprctl`.

```qml
pragma Singleton
import QtQuick
import Quickshell
import Quickshell.Io
import Quickshell.Hyprland

Singleton {
    id: root
    property var state: null          // last vdstatus
    property int seq: 0

    function refresh() { status.running = true }
    function run(cmd) { ctl.command = ["hyprctl", "-j", "vdctl", JSON.stringify(cmd)]; ctl.running = true }
    function switchTo(desktop, output) { run({ op: "switch", desktop: desktop, output: output }) }
    function moveWindow(address, desktop, output) { run({ op: "move", window: address, desktop: desktop, output: output }) }

    Process {
        id: status
        command: ["hyprctl", "-j", "vdstatus"]
        stdout: StdioCollector { onStreamFinished: { root.state = JSON.parse(text); root.seq = root.state.seq } }
    }
    Process { id: ctl }

    Connections {
        target: Hyprland
        function onRawEvent(event) {
            if (!event.name.startsWith("vdm.")) return
            const e = JSON.parse(event.data)
            if (e.seq <= root.seq) return                        // already in the snapshot
            if (e.seq !== root.seq + 1 || event.name === "vdm.ready") return root.refresh()
            root.seq = e.seq
            if (event.name === "vdm.desktop") { /* update root.state.groups */ }
            else root.refresh()
        }
    }
    Component.onCompleted: refresh()
}
```

### Shell

```sh
# Follow the plugin's events
socat -U - "UNIX-CONNECT:$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket2.sock" | grep '^vdm\.'

# Switch the group of DP-2 to desktop 2
hyprctl -j vdctl '{"op":"switch","desktop":2,"output":"DP-2"}'
```

## Removed commands

The debug commands of the old plugin were deprecated in v0.1 and removed in v0.4; Hyprland now answers `unknown request`:

| Command | Replaced by |
|---|---|
| `vdlist`, `vdlayout`, `vdinfo <n>` | `vdstatus`, `vdwindows` |
| `vdminfo` | `vdm.ready` event, `hyprctl plugin list` |
| `printmonitorinfo <n>` | `vdstatus` (slot geometry), `hyprctl monitors` |
