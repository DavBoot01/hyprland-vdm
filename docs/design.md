# Design

This document explains how hyprland-vdm works: the concepts it is built on, how it reacts to the displays connected to the machine, and why it was designed this way. The configuration options are listed in [configuration.md](configuration.md); the interface for external applications is described in [ipc.md](ipc.md).

> **Status.** This is the design as implemented in v0.4.

## Contents

- [Overview](#overview)
- [Concepts](#concepts)
- [Monitor profiles](#monitor-profiles)
- [Virtual desktops](#virtual-desktops)
- [Application rules](#application-rules)
- [Lifecycle](#lifecycle)
- [Coexistence with the user configuration](#coexistence-with-the-user-configuration)
- [Errors, logging and compatibility](#errors-logging-and-compatibility)
- [Testing](#testing)
- [Glossary](#glossary)

## Overview

Hyprland gives every monitor its own set of workspaces. hyprland-vdm adds **virtual desktops** on top: a desktop is a set of workspaces, one per monitor, that are shown together, so switching to desktop 2 changes every monitor at once. The plugin also recognises which displays are connected and applies a matching display layout, replacing tools such as kanshi, because the order of the monitors decides which workspaces each one shows.

```mermaid
flowchart LR
    cfg["hyprland.lua<br/>vdm.output · vdm.profile<br/>vdm.defaults · vdm.desktops"]
    hw["Connected outputs<br/>EDID + connector"]
    subgraph plugin ["hyprland-vdm"]
        decl["Declarations"]
        sel["Profile selection"]
        slots["Slots"]
        vd["Groups and desktops"]
    end
    mon["Monitor rules"]
    ws["Workspace rules<br/>and workspaces"]
    ui["External clients<br/>yk-qshell · bars · scripts"]
    cfg --> decl --> sel
    hw --> sel
    sel --> mon
    sel --> slots --> vd --> ws
    ui -- "socket1: commands, queries" --> vd
    vd -- "socket2: vdm.* events" --> ui
```

*From the configuration and the connected outputs to monitor rules and workspaces.*

Everything is driven by the configuration in `hyprland.lua`, which is the only source of truth: the plugin keeps no state across Hyprland restarts.

## Concepts

| Term | Meaning |
|---|---|
| **Output** | A display as Hyprland sees it, identified at runtime by its connector name (`eDP-1`, `DP-3`, …). |
| **Profile** | A named set of outputs with their layout (position, mode, scale, …), chosen automatically when exactly those displays are connected. |
| **Slot** | The position of an enabled output in the active profile: slot 0 is the first output, slot 1 the second, and so on. |
| **Desktop** | A numbered set of workspaces, one per slot, shown together. Desktop 2 means the same thing on every slot. |
| **Group** | A set of slots that switch desktop together. Each group has its own active desktop; by default all slots are in the group `main`. |
| **Static slot** | A slot that never switches desktop, e.g. a laptop panel that always shows chat and mail. |
| **Lane** | A block of `stride` workspace ids used by one slot or one output. |

### Workspace ids

The workspace of desktop `d` on lane `L` has id `L × stride + d`. With the defaults (`count = 5`, `stride = 100`) slot 0 uses workspaces 1–5, slot 1 uses 101–105 and slot 2 uses 201–205.

A lane normally follows the slot (binding `slot`): lane 0 is the first output of whatever profile is active, so the workspaces follow the position in the layout. An output can instead be bound to its own lane (binding `output`, with an explicit `lane` number): its workspaces then follow the physical display and are shown only while it is connected. The lane number is explicit so that editing the configuration never renumbers workspaces.

```mermaid
flowchart TB
    subgraph main ["group main · active desktop 2"]
        s0["slot 0 · left<br/>lane 0 → ws 1…5<br/>shows 2"]
        s1["slot 1 · right<br/>lane 1 → ws 101…105<br/>shows 102"]
    end
    subgraph side ["group side · active desktop 4"]
        s2["slot 2 · vertical<br/>lane 2 → ws 201…205<br/>shows 204"]
    end
    subgraph st ["static"]
        s3["slot 3 · embedded<br/>lane 3 → ws 301 only"]
    end
```

*Four outputs with the defaults. Switching `main` to desktop 3 shows 3 and 103 and leaves slots 2 and 3 alone. An output bound to lane 10 would always use 1001–1005, whatever its slot.*

Some consequences of the scheme:

- `stride` must be larger than `count`, otherwise the ids of adjacent lanes overlap; the plugin raises a stride that is too small.
- Only the first `max_slots` slots (default 4) get a lane; further slot-bound outputs are left alone and a warning is reported. Output lanes must be at or above `max_slots`, must be unique, and no id may exceed 2³¹−1.
- A static slot uses only the first workspace of its lane.
- The **reserved range** is every id `L × stride + 1 … L × stride + count` for the slot lanes `0 … max_slots − 1` and the declared output lanes. Those are the **managed workspaces**; the plugin never touches anything else.
- Because the scheme is simple arithmetic, a client that knows `count`, `stride` and `max_slots` can map any workspace id seen in Hyprland's own events to a desktop (`id mod stride`) and a lane (`id div stride`) without asking the plugin.
- `vdm.workspace(desktop, target)` returns the id of a desktop on a slot index or on an output with its own lane, for use in ordinary window rules, e.g. `hl.window_rule({ match = { class = "thunderbird" }, workspace = tostring(vdm.workspace(4, 0)) })`. It refuses slot-bound outputs by name, because their id depends on the active profile.

### Workspace names

Managed workspaces are named from `name_template` (default `{name}:{target}`), where `{name}` is the desktop name, `{index}` its number and `{target}` the slot index (slot binding) or the output name (output binding). Renaming a desktop at runtime renames its workspaces on every lane; runtime names are lost on reload, where the configuration names apply again.

## Monitor profiles

### Why the plugin manages displays

The order of the monitors decides which lane each one uses. Ordering by connector name, as the plugin does today, changes whenever a cable moves to another port, and an external tool such as kanshi can change the layout without the plugin knowing. Managing the display layout in the plugin makes the slot order part of the user's configuration.

Goals:

- recognise displays by their EDID data (make, model, serial), so that a display keeps its settings whatever port it is plugged into;
- plug and play: react to cables being connected and disconnected with no user action;
- behave predictably when the connected displays match no profile exactly, including displays never seen before;
- define the slot order used by the desktops.

Not in the first version: lid switch handling (a closed laptop panel is still a connected output), acting as a wlr-output-management client or server for other tools, and remembering manual changes across restarts.

### Recognising outputs

An output declaration (`vdm.output`) selects displays either by EDID (any combination of `make`, `model`, `serial`) or by `connector` (e.g. `eDP-1`), never both. Connector selectors are meant for outputs that never move between ports, such as internal panels.

EDID fields are compared one by one, exactly (case-sensitive, after trimming spaces), with the values Hyprland reports in `hyprctl monitors -j`. An omitted field matches anything; an explicit empty string matches only an empty field. Comparing the whole description string was rejected: it breaks when a field is empty or when Hyprland changes how the vendor is printed (0.57 switched from PNP codes to registry names), and `desc:` selectors are prefix matches that cannot tell two identical monitors apart.

When a display matches several declarations the most specific wins: `connector`, then make + model + serial, then fewer EDID fields; remaining ties go to the first declared, with a warning. When two displays match the same declaration (two identical monitors declared without serial), the one with the lowest connector name in natural order gets it and the others are treated as unknown, with a warning. Identity is resolved from the data available when the output appears, never from its mode, position or enabled state.

The **connected set** is every display physically connected, including those disabled by a profile; headless and fallback outputs created by Hyprland are not part of it.

### Choosing a profile

A profile **matches exactly** when all its outputs are connected and nothing else is. It **matches partially** when all its outputs are connected plus some others, the **extra outputs**. Disabled profile outputs count as profile outputs. A profile with any output missing is never chosen.

The plugin chooses:

1. the first exact match, in declaration order;
2. otherwise the partial match with the most profile outputs (ties: first declared);
3. otherwise no profile (**fallback**): every connected output is an extra output.

The same connected set and configuration always give the same result.

```mermaid
flowchart TD
    start(["Connected set changed<br/>or configuration reloaded"]) --> id["Recognise outputs"]
    id --> exact{"Exactly matching<br/>profile?"}
    exact -- yes --> e["First exact match<br/>in declaration order"]
    exact -- no --> partial{"Partially matching<br/>profiles?"}
    partial -- yes --> p["Most profile outputs<br/>tie: first declared"]
    partial -- no --> f["Fallback: no profile"]
    p --> ex["Extra outputs: profile extra<br/>otherwise defaults.extra"]
    f --> dx["Every output:<br/>defaults.extra"]
    e --> apply["Apply the selection"]
    ex --> apply
    dx --> apply
```

*Profile selection.*

Examples with the configuration in [configuration.md](configuration.md#example-a-laptop-with-several-docks) (`?` is an unknown display):

| Connected | Selected | Kind | Extra outputs |
|---|---|---|---|
| embedded | `alone` | exact | — |
| embedded, home_1, home_2 | `home` | exact | — |
| embedded, home_1, home_2, portable | `home_extended` | exact | — |
| embedded, home_1, home_2, `?` | `home` | partial | `?` mirrors home_1 (`home.extra`) |
| embedded, meeting_437, `?` | `meetingroom_437` | partial | `?` mirrors embedded |
| embedded, `?` | `alone` | partial | `?` extended to the right (`defaults.extra`) |
| embedded, home_1, work_2 | `work2` | partial | home_1 (known) extended to the right, with its own mode |
| embedded, home_1 | `alone` | partial | home_1 extended to the right (`home` needs home_2) |
| `?` only (desktop PC) | — | fallback | `?` at `0x0` |
| `?`, `?` | — | fallback | both extended to the right, in connector order |

### Extra outputs

Each profile can say what to do with extra outputs (`extra`); otherwise `defaults.extra` applies, and in fallback it applies to every output. The action is `extend` (placed next to the layout), `mirror` (mirror a profile output) or `disable`.

- Unknown displays use the mode and scale of the policy; known displays keep the settings of their own declaration.
- Extended outputs are placed one after the other in the `placement` direction, starting at the edge of the bounding box of the profile's enabled outputs, aligned to its top (horizontal) or left (vertical) edge, in natural connector order, never overlapping.
- In fallback the first output in connector order goes to `0x0` and the others follow it.
- The plugin never leaves every display off: if a policy would (e.g. `disable` in fallback), the first output is enabled and extended, with a warning.

### Hot-plug

Selection runs again when the connected set changes (Hyprland's `monitor.newMon` and `monitor.destroyMon`) and after every configuration reload. Enabling and disabling outputs, including what the plugin itself does, does not trigger it.

Changes are debounced (`debounce_ms`, default 500 ms), so a docking station connecting several displays causes one profile change. So that the first modeset of a new display already uses the right mode and scale, the plugin installs a provisional rule for it synchronously when it appears, before Hyprland configures it; the final layout follows after the debounce.

Applying is idempotent: if the selection and the resulting settings do not change, nothing is re-applied and no event or notification is emitted. If the plugin starts with no output connected (loaded from the configuration at startup), selection waits for the first output; losing the last output causes no errors.

```mermaid
sequenceDiagram
    participant D as Display
    participant H as Hyprland
    participant P as hyprland-vdm
    D->>H: cable connected
    H->>P: monitor.newMon
    P->>H: provisional monitor rule
    H->>H: first modeset with declared mode and scale
    Note over P: debounce restarts on every connect or disconnect
    D->>H: more outputs (docking station)
    H->>P: monitor.newMon
    P->>P: debounce expires, profile selection
    alt selection changed
        P->>H: all rules of the selection, one apply
        P->>P: update slots, create or merge workspaces
        P-->>H: vdm.profile.applied and vdm.profile event
    else selection unchanged
        Note over P: nothing re-applied, no event
    end
```

*Hot-plug of a docking station with two outputs.*

### Applying a profile

The plugin installs one monitor rule per connected output, keyed by connector name (it has already recognised the display), and installs all the rules of a selection before Hyprland applies them, so that a profile change causes at most one modeset per output. For connected displays the plugin's rules take precedence over `hl.monitor` rules; `hl.monitor` keeps applying to outputs the plugin does not configure, such as headless ones.

Hyprland clears all monitor rules on reload and re-applies them before `config.reloaded`. To avoid a visible modeset on every reload, the plugin re-installs its rules while the configuration is being parsed, from its Lua functions, rather than after the reload. On unload it removes its rules and lets Hyprland re-apply the user's.

Position `auto` in a profile is resolved by the plugin as "to the right of the previous entries", so the result does not depend on Hyprland's own auto-placement order.

### Slot order

The selection gives every enabled output its slot: first the enabled profile outputs in the profile's order, then the extended extra outputs in placement order. Disabled and mirroring outputs get no slot. Without any profile or output declaration the plugin installs no monitor rules at all: Hyprland's configuration stays in effect and slots follow the fallback order.

### Choosing a profile by hand

A client or a keybind can force a profile, for instance to present with the laptop panel only while an external monitor stays connected (`vdm.use_profile(name)`, `vdctl profile <name>`). It works only when all the profile's outputs are connected; the others are handled as extras. The forcing survives reloads while the profile exists and is still applicable, is dropped when the connected set changes, and `auto` drops it and selects again. Queries and events report it with `forced: true`.

### How Hyprland 0.57 applies monitor rules

What the implementation relies on, checked in Hyprland's sources (v0.57.2):

- **Identity is known at `monitor.newMon`.** The event is emitted when the output is added, before it is configured, and the EDID fields are already in the output object (`m_output->make`, `model`, `serial`). The description strings (`m_description`, `m_shortDescription`) are filled only later, so the plugin reads the three fields, not the descriptions.
- **A rule installed in the `newMon` handler drives the first modeset.** Right after `newMon`, Hyprland looks up the rule for the output (`monitorRuleMgr()->get()`) and applies it; the lookup sees whatever the handler added.
- **The last matching rule wins.** The lookup walks the rules from the last one, so a rule the plugin adds after the configuration's `hl.monitor` rules takes precedence. Rules are matched by connector name (or `desc:` prefix).
- **The plugin appends its rules instead of using `add()`.** `add()` first deletes every rule with the same selector, which would destroy the user's `hl.monitor` rule for that connector, with no way to restore it on unload. The plugin appends to the rule list and removes exactly its own rules, so the user's come back by themselves.
- **Rules are applied right after the parse.** At the end of a reload Hyprland applies every monitor rule synchronously, before `config.reloaded`, with no hook in between. The plugin therefore installs its rules from its own Lua functions: every `vdm.output`, `vdm.profile` and `vdm.defaults` call recomputes the selection with the declarations so far, so the last one leaves the final rules in place. A later `hl.monitor` rule for the same connector wins, hence the plugin section goes after the user's monitor rules.
- **One apply per iteration.** Changing rules only schedules a reload; Hyprland applies every rule when it next checks outputs, before rendering. All rules of a selection installed in the same event-loop iteration therefore cause one modeset per output, and installing them on `config.reloaded` is early enough to avoid a second modeset after a configuration reload.
- **wlr-output-management wins over every rule.** When a client such as kanshi has set an output, the lookup overrides the rule with that client's state. The protocol object (`PROTO::outputManagement`) is not exported by the Hyprland binary, so a plugin cannot query it; the plugin compares where the outputs end up with where its rules put them and warns when they differ.

### Observability and conflicts

After a selection is applied the plugin emits the Lua event `vdm.profile.applied(profile, kind)` and the socket2 event `vdm.profile`; `vdprofile` shows the connected outputs with their identity, the matched declarations, the selected profile and the slots, and `vdprofile identify` prints a ready-to-paste `vdm.output(...)` line for every connected display. When `defaults.notify` is on, a profile change shows a notification, mentioning unknown displays with a hint to run `vdprofile identify`.

kanshi and other wlr-output-management clients override Hyprland's monitor rules, so they cannot be used together with profiles. The plugin warns when it detects an override on an output it configures.

## Virtual desktops

### Switching

Switching a group to desktop `d` creates, for every slot of the group, the workspace of `d` on the slot's lane if it is missing, moves it to the slot's output if it is elsewhere, and shows it. All outputs of the group change in the same event-loop iteration and one `vdm.desktop` event is emitted. Switching to the desktop already shown does nothing.

The group to switch is the one given explicitly; otherwise the group of the given output (an error if that output is static or unmanaged); otherwise the group of the focused output; otherwise `main`. A bar on a specific monitor should pass its output, so that clicking it switches the right group.

Switching never moves keyboard focus to another output and never warps the cursor. `next` and `prev` move from the group's active desktop and wrap around when `wrap` is on. The fullscreen state of windows is untouched (each workspace keeps its own), a special workspace open on an output of the group stays open above the new workspace, and pinned windows stay on their output.

```mermaid
flowchart TD
    req(["switch to desktop d"]) --> g{"group or output<br/>argument?"}
    g -- yes --> G1["G = given group, or group<br/>of the given output"]
    g -- no --> f{"focused output<br/>in a group?"}
    f -- yes --> G2["G = its group"]
    f -- "no: static or unmanaged" --> G3["G = main"]
    G1 & G2 & G3 --> same{"d is the active<br/>desktop of G?"}
    same -- yes --> noop["nothing to do"]
    same -- no --> loop["for every slot of G:<br/>create ws lane × stride + d if missing<br/>move it to the slot's output<br/>show it"]
    loop --> keep["focus and cursor unchanged"]
    keep --> evt["one vdm.desktop event"]
```

*Switching a group.*

### Moving, focusing and swapping windows

- **Move.** `move_window(d)` moves a window (the focused one by default) to desktop `d` on the destination slot: the one given (by slot or output), otherwise the window's current slot. A static destination takes the window on its only workspace. With `follow` the destination group then switches to `d`. A floating window moved with `x`/`y` is placed at that position relative to the destination output, kept inside it; on the same desktop and output this just repositions it. Without `x`/`y`, a floating window moved to another output keeps its position and size relative to the output, scaled to the new output. Tiled windows are placed by the layout.
- **Focus.** `focus_window(address)` switches the window's group to the window's desktop if needed and then focuses the window. It is the only operation that moves focus to another output. On a static slot it only focuses; on unmanaged and special workspaces it behaves like Hyprland's `focuswindow`.
- **Swap.** `swap_windows(a, b)` exchanges two tiled windows like Hyprland's `swapwindow`: on the same workspace they exchange layout positions, on different workspaces each takes the other's place. Floating, fullscreen or unmanaged windows are refused.

These operations exist mainly for a window-management view in yk-qshell, where desktops are drawn as rectangles with their windows inside and windows are dragged between outputs and desktops.

### Native workspace changes

When `sync_external` is on (default) and a managed workspace becomes active through something other than the plugin (a native keybind, `hyprctl dispatch`, a bar), the plugin takes it as a switch: the group's active desktop becomes that desktop and the other slots of the group follow. The plugin ignores the changes it makes itself, so there are no feedback loops, and static slots never trigger this. With `sync_external` off, native changes are ignored and the next switch restores the group.

### Outputs appearing and disappearing

When a slot disappears, the windows of each of its workspaces move to the same desktop on the first remaining slot of the same group, or on slot 0 if the group has no slot left; windows of a static slot go to desktop 1. If no output is left nothing moves. Lanes no longer in use lose their rules and persistence, so Hyprland destroys them once empty.

A new slot gets its workspaces created and shows its group's active desktop (desktop 1 if static). With slot binding, when a profile change gives a slot to a different output, the lane's workspaces move to the new output with their windows, keeping their layout. With output binding, a display that comes back gets its lane again, but windows that were merged elsewhere stay where they are.

```mermaid
flowchart TD
    gone(["slot S disappears"]) --> any{"any output left?"}
    any -- no --> nothing["nothing is moved"]
    any -- yes --> same{"another slot in<br/>the same group?"}
    same -- yes --> first["target = first remaining<br/>slot of the group"]
    same -- no --> zero["target = slot 0"]
    first & zero --> merge["for every desktop d:<br/>windows of S, d → target, d<br/>static S → target, desktop 1"]
    merge --> drop["S's lane loses rules<br/>and persistence"]
```

*Unplugging an output. With slots 0 and 1 in `main`, unplugging slot 1 merges 102 into 2, 103 into 3, and so on.*

### Persistence

Every workspace of every active lane exists and is persistent while the lane is active (desktops 1 to `count`, or only desktop 1 for static slots). Persistence is implemented with workspace rules owned by the plugin (`persistent`, `monitor`, `default_name`), because Hyprland re-evaluates persistence against workspace rules on every reload and monitor change: setting the flag on the workspace alone does not last. The rules are re-installed after every reload and removed when a lane is deactivated or the plugin unloads.

### Swipe gesture

With `swipe` enabled, a horizontal swipe with the configured number of fingers that starts on an output with a non-static managed slot switches that slot's group to the next or previous desktop once the swipe covers `distance` logical pixels (shorter swipes do nothing). The plugin cancels the gesture events so that Hyprland's own workspace swipe does not run. Swipes starting on static or unmanaged outputs, vertical swipes and swipes with another number of fingers are left to Hyprland. One swipe moves at most one desktop and follows `wrap`; the workspaces do not follow the fingers in this version.

Native workspace swipe gestures with the same number of fingers should be removed from the configuration: they would move single outputs outside the reserved range.

How it works with Hyprland 0.57: swipes reach a plugin as the cancellable events `gesture.swipe.begin`, `update` and `end`; a cancelled event reaches neither Hyprland's own gestures (`hl.gesture`) nor the client under the cursor. The beginning only tells the number of fingers, so a candidate swipe (right number of fingers, focused output with a non-static managed slot) is held back until the movement shows a direction: horizontal swipes stay with the plugin and switch on release, vertical ones are handed back to Hyprland by replaying the held events through its input manager. A swipe too short to show a direction does nothing.

## Application rules

*Available from v0.4.*

An application rule opens an application on a desktop and, optionally, on a given slot, output or group: `vdm.app_rule({ match = { class = "thunderbird" }, desktop = 4, output = "laptop" })`. `vdm.workspace` already gives the id of a desktop on a slot or on an output with its own lane, for ordinary window rules; application rules add what an id written in the configuration cannot express: outputs that follow their slot (their ids depend on the profile), groups, and "the output where the application opens".

### Native window rules

The plugin turns every application rule into a real Hyprland window rule with a `workspace` effect: the same rule engine as `hl.window_rule`, so the window appears directly in its place (no flicker) and `match` takes the same properties with the same syntax (`class`, `title`, `initial_class`, `initial_title`, `tag`, `xwayland`, …). The `workspace` effect is `"<id> silent"`, or `"<id>"` with `follow`.

The target is resolved to a workspace id when the rules are installed, and again whenever the answer may change:

| Target | Resolved to | Re-resolved when |
|---|---|---|
| `slot = i` | the slot using lane `i` | slots change |
| `output = "name"` | the slot of that output: a declared name (through the active profile) or a connector | the profile or the slots change |
| `group = "name"` | the first slot of the group | slots change |
| none | the slot of the output with keyboard focus, where Hyprland opens new windows | focus moves to another output, slots change |

A static slot has only desktop 1, so a rule that targets it uses its only workspace. When the target does not exist (output not connected, disabled or mirrored, empty group, slot without an output), the rule falls back to the first managed slot, and `vdrules` says so. Without a target and with the focus on an unmanaged output, the rule is suspended: Hyprland places the window as usual.

Hyprland clears its window rules on every configuration reload, so the plugin installs its rules again after each reload. When a rule changes it is removed and added again, at the end of Hyprland's list: the plugin's `workspace` effect therefore wins over a `workspace` or `monitor` set by `hl.window_rule` for the same window, as the plugin's workspace rules win over the user's.

### Follow

With `follow = true` the window opens on its workspace with focus (no `silent`) and, once it is mapped, the group of its slot switches to the rule's desktop, whatever `sync_external` says. Without `follow` the window opens silently and nothing else changes.

### Launching an application on a desktop

`vdm.exec(cmd, { desktop, slot | output | group, follow })` and `vdctl exec` run a command through `/bin/sh -c` and place the windows it opens. The plugin uses Hyprland's exec rules: the process gets a token in `HL_EXEC_RULE_TOKEN` and a window rule matching that token (or the process id) is registered for one minute; exec rules are applied after every other rule, so they win over application rules. The window of an application that hands the launch to an already running instance (most browsers) is not placed, because it does not come from the new process.

### Rules and windows already open

Rules apply when a window opens. `vdctl apply_rules [window=<address>]` and `vdm.apply_rules(address?)` apply them to windows already open: every window (or the given one) that matches an application rule is moved, silently, to the rule's current workspace; when several rules match, the last one wins, as in Hyprland. Windows on special workspaces are left alone.

### Ownership and unload

The rules are built by Hyprland (`CWindowRule::buildFromExecString`) and then given their matches, so their memory belongs to Hyprland even when a window still holds one after the plugin is unloaded. On unload the plugin removes every rule it registered, exec rules included.

## Lifecycle

```mermaid
stateDiagram-v2
    [*] --> Init : plugin load
    Init --> [*] : API hash mismatch
    Init --> Parsing : functions registered, reload requested
    Parsing --> Waiting : no output connected
    Parsing --> Active : outputs connected
    Waiting --> Active : first output connected
    Active --> Active : hot-plug, switch
    Active --> Waiting : last output disconnected
    Active --> Parsing : config.preReload
    Active --> [*] : unload
    Waiting --> [*] : unload
    Init : PLUGIN_INIT, version check
    Parsing : declarations rebuilt
    Waiting : selection deferred
    Active : profile applied, desktops managed
```

*Plugin lifecycle.*

### Load

On load the plugin first checks that it was built for the running Hyprland: it links against Hyprland's internal C++ ABI, so a different build is undefined behaviour, and it refuses to load with a notification asking to rebuild. It then registers its Lua functions and events, its hyprctl commands and its event listeners.

The plugin's configuration section can only run once the plugin exists. Hyprland parses the configuration once before a plugin loaded with `hl.plugin.load` exists, which is why the section is guarded with `if hl.plugin.vdm then … end`, and reloads it after loading any plugin, from the configuration or by hand (`hyprctl plugin load`). The plugin therefore sets everything up on that reload, in order: declarations, profile selection, slots and groups, workspaces and rules; with no output connected it waits for the first one.

Existing workspaces with managed ids are adopted with their windows; only those on the wrong output are moved, and nothing else is touched. Each group starts on the desktop of the managed workspace shown on its first slot, or desktop 1.

### Configuration reload

Declarations are dropped when Hyprland starts a reload (`config.preReload`) and rebuilt from the new parse, then selection runs again. After every reload the plugin also registers its Lua events again: Hyprland 0.57 recreates its Lua event handler on reload and would otherwise stop delivering them to `hl.on` handlers. Each group keeps its active desktop if it still exists, otherwise it moves to the last one. When `count` decreases, the workspaces of the removed desktops lose their persistence; their windows stay where they are, reachable with native commands, and a warning names them. A configuration with errors leaves the previous valid state in place.

```mermaid
sequenceDiagram
    participant H as Hyprland
    participant L as hyprland.lua
    participant P as hyprland-vdm
    H->>P: config.preReload
    P->>P: drop declarations
    H->>H: clear monitor and workspace rules
    H->>L: parse
    L->>P: vdm.output, vdm.profile, vdm.desktops
    P->>H: monitor rules re-installed during the parse
    H->>H: apply monitor rules
    H->>P: config.reloaded
    P->>P: selection, active desktops kept
    P->>H: workspace rules re-installed
```

*Configuration reload.*

### Unload and restart

On unload the plugin removes its hyprctl commands, Lua functions and events, listeners, monitor rules and workspace rules, and drops the persistence of its workspaces. Windows stay where they are and every output keeps showing its current workspace; empty hidden workspaces are destroyed by Hyprland. No plugin code stays mapped, so the same file can be loaded again: GCC builds use `-fno-gnu-unique`, otherwise `dlclose` would be a no-op.

Nothing is persisted across Hyprland restarts in this version: every group starts on desktop 1 and runtime names are lost. Applications are placed again when they open, by [application rules](#application-rules).

## Coexistence with the user configuration

- Workspaces outside the reserved range, named workspaces and special workspaces are never created, moved, renamed or switched by the plugin, and switching never opens or closes a special workspace.
- If a user workspace rule targets a single id in the reserved range, the plugin's rule wins and a warning names the user rule, once per reload. Rules with selectors (`r[1-10]`, `name:…`, `m[…]`) are not conflicts; note that Hyprland does not make workspaces persistent through range selectors.
- The plugin never changes or removes user workspace rules: it only adds and removes its own.
- Native workspace keybinds on managed workspaces keep working and are followed through [native workspace changes](#native-workspace-changes).
- Monitor rules: see [applying a profile](#applying-a-profile); kanshi cannot be used together with profiles.

- Window rules: the plugin's [application rules](#application-rules) come after the user's, so their `workspace` wins for the same window; every other effect of `hl.window_rule` is untouched.

## Errors, logging and compatibility

- Supported Hyprland version: 0.57.x.
- No exception reaches Hyprland: hyprctl handlers, Lua functions, listeners and timers catch everything. Lua functions report errors as Lua errors; the rest are logged and notified.
- Configuration errors are Lua errors shown in Hyprland's error overlay, naming the function, the declaration and the field (duplicate names, references to undeclared outputs, an output listed twice in a profile, a profile with no enabled output, `mirror_of` pointing to a disabled or non-profile output, and the lane errors listed under [workspace ids](#workspace-ids)).
- Runtime failures (e.g. a workspace that cannot be created) are logged and notified at error level, and the operation continues with the remaining outputs. The same warning or error is not notified more than once every 10 seconds.
- The plugin logs through Hyprland's logger with the prefix `[vdm]`, mapping its levels to Hyprland's, without a log file of its own.

## Testing

- **Unit tests** (GoogleTest, `just unit`) cover the pure logic in `src/core`, which builds without Hyprland headers: the workspace id scheme and slot ordering today, output recognition and profile selection later (fed with recorded `hyprctl monitors -j` data).
- **Smoke tests** (`just smoke-all`) run the plugin in a nested Hyprland with three outputs, in several scenarios (user rules, windows, plugin loaded from the configuration): load, commands, reload, hot-plug, unload and load/unload cycles. They read socket2 with `socat` to check events and validate JSON answers against the schemas in [`docs/schema/`](schema/).
- In the nested instance every `WAYLAND-n` output has the same EDID data, so test configurations select outputs by connector; hot-plug uses `hyprctl output create wayland` and `output remove`. Gestures cannot be tested there and are checked by hand.

## Glossary

| Term | Meaning |
|---|---|
| **API version** | Version of the external interface, `api` in queries and `v` in events. |
| **Binding** | Whether a lane follows a slot (`slot`) or a physical display (`output`). |
| **Client** | External application using the plugin's commands and events, e.g. yk-qshell. |
| **Connected set** | Every display physically connected, including disabled ones. |
| **Extra output** | A connected display that is not part of the selected profile. |
| **Forced profile** | A profile chosen by hand instead of automatically. |
| **Managed workspace** | A workspace whose id is in the reserved range. |
| **Match kind** | How the profile was selected: `exact`, `partial` or `fallback`. |
| **Reserved range** | The workspace ids the plugin owns. |
| **Sequence number** (`seq`) | Counter of the events posted since the plugin was loaded, also reported by queries. |
| **Snapshot** | The result of a query, consistent with the event whose `seq` it reports. |
| **Transition** | A period in which the plugin's state is changing: hot-plug debounce, a selection being applied, a configuration reload. |
