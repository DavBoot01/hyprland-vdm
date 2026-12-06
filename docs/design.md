# Design

This document explains how hyprland-vdm works: the concepts it is built on, how it reacts to the displays connected to the machine, and why it was designed this way. The configuration options are listed in [configuration.md](configuration.md); the interface for external applications is described in [ipc.md](ipc.md).

> **Status.** This is the design as implemented in v0.11, with [sticky windows](#sticky-windows).

## Contents

- [Overview](#overview)
- [Concepts](#concepts)
- [Monitor profiles](#monitor-profiles)
- [Virtual desktops](#virtual-desktops)
- [Application rules](#application-rules)
- [Dynamic desktops](#dynamic-desktops)
- [Docking](#docking)
- [Sessions](#sessions)
- [Capturing a layout](#capturing-a-layout)
- [Desktop properties](#desktop-properties)
- [Scratchpads](#scratchpads)
- [Sticky windows](#sticky-windows)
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

Everything is driven by the configuration in `hyprland.lua`, which is the only source of truth: until v0.6 the plugin keeps no state across Hyprland restarts; from v0.7 it keeps its runtime state in a [session](#sessions) file, which never overrides the configuration.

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

- `stride` must be larger than the highest desktop number (`count`, or `max` with [dynamic desktops](#dynamic-desktops)), otherwise the ids of adjacent lanes overlap; the plugin raises a stride that is too small.
- Only the first `max_slots` slots (default 4) get a lane; further slot-bound outputs are left alone and a warning is reported. Output lanes must be at or above `max_slots`, must be unique, and no id may exceed 2³¹−1.
- A static slot uses only the first workspace of its lane.
- The **reserved range** is every id `L × stride + 1 … L × stride + count` for the slot lanes `0 … max_slots − 1` and the declared output lanes. Those are the **managed workspaces**; the plugin never touches anything else.
- Because the scheme is simple arithmetic, a client that knows `stride` and `max_slots` can map any workspace id seen in Hyprland's own events to a desktop (`id mod stride`) and a lane (`id div stride`) without asking the plugin.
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

Not in the first version: lid switch handling (a closed laptop panel is still a connected output; added in v0.6, see [lid](#lid)), acting as a wlr-output-management client or server for other tools, and remembering manual changes across restarts (from v0.8 a layout arranged by hand can be [captured](#capturing-a-layout) as a profile).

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

Switching never moves keyboard focus to another output and never warps the cursor. `next` and `prev` move from the group's active desktop and wrap around when `wrap` is on. The fullscreen state of windows is untouched (each workspace keeps its own), a special workspace open on an output of the group stays open above the new workspace (but for the left desktop's [scratchpads](#scratchpads), which close), and pinned windows stay on their output.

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

A new slot gets its workspaces created and shows its group's active desktop (desktop 1 if static). With slot binding, when a profile change gives a slot to a different output, the lane's workspaces move to the new output with their windows, keeping their layout. With output binding, a display that comes back gets its lane again. From v0.6 the windows the plugin merged away from a display go back to it when it gets a slot again, whatever the binding ([windows back on their display](#windows-back-on-their-display)); with `restore = false` they stay where they were merged.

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

Every workspace of every active lane exists and is persistent while the lane is active (desktops 1 to the current number of desktops, or only desktop 1 for static slots). Persistence is implemented with workspace rules owned by the plugin (`persistent`, `monitor`, `default_name`), because Hyprland re-evaluates persistence against workspace rules on every reload and monitor change: setting the flag on the workspace alone does not last. The rules are re-installed after every reload and removed when a lane is deactivated or the plugin unloads.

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

## Dynamic desktops

*Available from v0.5.*

Without `min`, `max` and `dynamic` the number of desktops is fixed by `count`, as before v0.5. Dynamic desktops let it change at runtime between a floor and a ceiling: by hand, from a shell's options panel or a keybind (`create`, `destroy`), or by itself, keeping a number of empty desktops at the end (`spare`), as GNOME does. The workspace id scheme does not change: desktop `d` on lane `L` is still `L × stride + d`, so a desktop's number and its workspace ids stay tied together, and removing a desktop in the middle renumbers the following ones.

### Configuration and runtime state

`vdm.desktops` gets three fields:

| Field | Type | Default | Notes |
|---|---|---|---|
| `min` | integer | `1` | There are never fewer desktops. `1 ≤ min ≤ max`. |
| `max` | integer | `stride − 1` | There are never more desktops. `max < stride`. Required with `dynamic`: an automatic number of desktops needs a stated ceiling. |
| `dynamic` | table \| `false` | `false` | `{ spare = n, shrink_delay_ms = t }`: keep `n` empty desktops at the end (default `spare = 1`, `spare ≥ 1`); wait `t` ms without changes before removing one (default `1000`, `t ≥ 0`). Needs `min < max` and an explicit `max`. |

How they combine with `count`:

- Without `min`, `max` and `dynamic`, `count` (default 5) means `min = max = count`: the number is fixed, exactly as in v0.4, and `create` and `destroy` always answer `not_applicable`.
- `count` together with `min`, `max` or `dynamic` is a configuration error (`field 'count': cannot be combined with min, max or dynamic`): two ways of saying the same thing would only raise the question of which one wins.
- `dynamic` with `min = max` is an error: there would be nothing to add or remove. `dynamic` without `max` is an error (`field 'max': required with dynamic`); without `dynamic`, `max` defaults to `stride − 1`.
- The checks that use `count` today use `max`: `stride > max`, and the highest managed id (`(max_slots − 1) × stride + max`, or the highest output lane's) must not exceed 2³¹−1. Entries of `names` beyond `max` are ignored; the first `max` must be unique.

Configuration and runtime state are kept apart, as they already are for active desktops and runtime names:

| Configuration (rebuilt on every reload) | Runtime state (kept by the plugin) |
|---|---|
| `min`, `max`, `dynamic.spare`, `names`, `stride`, `max_slots` | the current number of desktops `n`, `min ≤ n ≤ max` |
| | the desktop names (configured, renamed, shifted by renumbering) |
| | the active desktop of each group |

`n` is set at the first setup (see [adoption](#adoption-and-native-changes)) and then changes only through `create`, `destroy`, `spare` and the clamp on reload. Everything that uses `count` in v0.4 uses `n`: persistent workspaces and their rules, `next`, `prev` and `wrap`, swipe, the range accepted by `switch`, `move`, `rename` and `vdwindows`, the merge of a disappearing slot's workspaces, and `locate` (which ids are desktops).

Two ranges per lane follow, and this section uses the terms in this sense:

- The **reserved range** is `L × stride + 1 … L × stride + max`: the ids the plugin may use. A user workspace rule on a single id in it is reported as a conflict even beyond `n`, because the plugin may need that id later. `vdstatus.reserved` reports it; with a fixed number it is the same as today.
- The **managed workspaces** are `L × stride + 1 … L × stride + n` of the active lanes: the desktops that exist now. Ids from `n + 1` to `max` are reserved but not managed: the plugin neither creates, follows nor counts them until `n` reaches them.

**Reload.** A configuration reload keeps `n`, clamped to the new `[min, max]`. Resetting it to `min` was rejected: every reload would remove desktops that have windows. When the clamp lowers `n` (the new `max` is below it), the desktops above `max` are released as when `count` decreases in v0.4: their workspaces lose persistence, their windows stay where they are and a warning names them. When it raises `n` (the new `min` is above it), the missing desktops are added at the end, as with `create`. Spare is then evaluated. Names keep the v0.4 rule: runtime names, including those shifted by renumbering, are dropped and the configured names apply again by position; desktops beyond `names` are named by their number. A configuration with errors keeps the previous `min`, `max`, `spare` and `n`.

### Adding a desktop

`create` appends desktop `n + 1`: a new desktop is always added at the end. For every active lane that is not static the plugin installs the workspace rule of the new id (`persistent`, `monitor`, `default_name`) and creates the workspace, or adopts it with its windows if it already exists (put there by a native command), exactly as at setup. No group switches and focus does not move; a client that wants to show the new desktop switches to it afterwards. The new desktop takes the configured name of its position unless another desktop already uses that name (after a renumbering), otherwise its number; `create` can also give it a name, as `rename` would.

### Removing a desktop and renumbering

`destroy k` removes desktop `k`. Its windows go to the previous desktop, `k − 1`. Desktop 1 has no previous one: its windows stay where they are and desktop 2 joins them, becoming the new desktop 1. In both cases the windows of `k` end up on desktop `max(k − 1, 1)` of the new numbering. Desktops `k + 1 … n` become `k … n − 1`: their windows move to the new ids, on every lane.

Changing the id of an existing Hyprland workspace was considered and rejected: `CWorkspace::m_id` is not meant to change, Hyprland emits no event for it, and bars, workspace rules and layouts would keep the old id. Windows are moved instead, with the same call `move` uses.

The sequence runs in one event-loop iteration, inside the guard that makes the plugin ignore its own workspace changes (`m_applying`), so Hyprland renders only the final state and no native-change follow-up is triggered:

1. **Check.** `n > min`, otherwise `not_applicable`; `1 ≤ k ≤ n`, otherwise `not_found`. The pure model computes the plan: for every active lane that is not static, the moves `(L, k) → (L, k − 1)` (none when `k = 1`) and `(L, d) → (L, d − 1)` for `d = k + 1 … n`; the new active desktop of each group; the new names.
2. **Remember.** The focused window, and the fullscreen mode of every window that will move.
3. **Move windows,** lane by lane, desktops in increasing order, so that every destination has already been emptied (except the merge target `k − 1`, which keeps its own windows). Moves are silent. A Hyprland window group (tabbed) moves as one. Floating windows keep their position, since they stay on the same output; tiled windows are placed again by the layout, in focus-history order, so the dwindle or master arrangement of a shifted desktop is rebuilt rather than kept. Windows on special workspaces are on no desktop and are not touched, but for the plugin's [scratchpads](#scratchpads), which follow their desktops (v0.10); pinned windows stay pinned on their output.
4. **Restore fullscreen.** A window that was fullscreen or maximized gets its mode back on its destination. Shifted desktops move into an emptied workspace, so this always works; on the merge target, which may already have a fullscreen window, the moved windows lose fullscreen (a workspace has at most one fullscreen window).
5. **Show.** Every slot that showed a workspace of a desktop `≥ k` is switched to that desktop's new id: a group whose active desktop was `k` now shows `max(k − 1, 1)`; one whose active desktop was after `k` shows the same windows under the number one lower; one before `k` is untouched. Groups are handled independently, each with its own active desktop. Slots showing a desktop other than their group's (after a native change with `sync_external` off) follow the same rule, so no slot is left on a removed id.
6. **Release.** The rule and persistence of desktop `n` are released on every lane; the workspace is empty and hidden, so Hyprland destroys it. Workspaces `k … n − 1` are renamed from `name_template`, since `{name}` and `{index}` changed.
7. **Focus.** If the focused window moved, it gets focus again; otherwise focus stays where it was. Focus never moves to another output and the cursor is not warped.
8. **Model and events.** `n` becomes `n − 1`, names and active desktops are updated, the events are posted (below), and spare is evaluated within the same operation.

Static slots are never renumbered: they use only the first workspace of their lane, which is not a desktop of any group. Inactive lanes (a slot lane with no output now, a disconnected output with its own lane) had their windows merged into another slot when they went away, so there is nothing to renumber; a window left on one of their ids by a native command stays where it is and is named in a warning, as for the desktops removed by a reload.

```mermaid
flowchart TD
    req(["destroy k"]) --> chk{"n > min and<br/>1 ≤ k ≤ n?"}
    chk -- no --> err["not_applicable / not_found<br/>nothing changes"]
    chk -- yes --> mv["every active lane L, not static:<br/>windows of k → k − 1 (none if k = 1)<br/>windows of d → d − 1, d = k+1 … n"]
    mv --> fs["restore fullscreen on destinations"]
    fs --> show["slots showing a desktop ≥ k:<br/>show its new id"]
    show --> rel["release rule and persistence of n<br/>rename k … n − 1"]
    rel --> foc["focus back on the moved focused window"]
    foc --> ev["vdm.desktops, then vdm.desktop<br/>per renumbered group"]
    ev --> sp["evaluate spare"]
```

*Destroying desktop `k` of `n`. With `n = 5`, `destroy 2` merges 2 into 1 and moves 3 → 2, 4 → 3, 5 → 4 on every lane (also 102 → 101, 103 → 102, …).*

**Cost.** One Hyprland move per window on desktops `k … n`, and one layout pass per touched workspace. With the usual numbers (a handful of desktops, tens of windows) this fits in one frame; destroying the last desktop moves only its own windows. The moves are synchronous: many windows delay that one frame rather than showing intermediate states.

**As seen by clients.** Commands and queries are both handled in Hyprland's event loop, so no query can observe a half-renumbered state: a snapshot is from before or after the whole operation. The operation posts, with consecutive `seq`: one `vdm.desktops` (new list, `cause: "destroy"`, `desktop: k`), then one `vdm.desktop` for each group whose active desktop number changed (`cause: "renumber"`, `previous` being the old number), then, after the usual 50 ms debounce, one `vdm.windows` with the touched ids. A client applying events one by one learns the new numbering before the new active desktops; a client that takes a new snapshot on `vdm.desktops` is also correct. A single combined event was rejected: it would be a new event shape for clients to learn, while these are the events they already handle, with the usual rule of one event per topic and per group.

### Spare desktops

With `dynamic = { spare = s }` the plugin keeps `s` empty desktops at the end:

- **Grow.** While fewer than `s` desktops at the end are empty and `n < max`, a desktop is added at the end, as by `create`. Occupying the last empty desktop therefore adds another.
- **Shrink.** While more than `s` desktops at the end are empty and `n > min`, the last desktop is removed, unless it is shown on an output (the active desktop of any group, or what a slot shows after a native change). Shrinking stops at the first desktop it may not remove.

Spare only adds and removes at the end, so it never renumbers and never moves a window: a desktop it removes is always empty. Empty desktops in the middle stay; `destroy` removes them.

A desktop is **empty** when none of its workspaces, on the active lanes that are not static, has a mapped window. Windows on special workspaces do not count (but for those in the desktop's own [scratchpads](#scratchpads), from v0.10), nor do pinned windows (they belong to whatever workspace their output shows). Being shown does not make a desktop occupied: switching to the last empty desktop adds nothing, opening a window there does.

Spare is evaluated:

- when a window opens, closes or moves between workspaces on a managed workspace, in the handler of the existing 50 ms `vdm.windows` debounce, so that a burst of changes is evaluated once and never inside Hyprland's own handlers;
- when a group's active desktop changes, by the plugin or through a native change: leaving an empty last desktop may let it go;
- after `create`, `destroy`, the first setup (after adoption), a configuration reload, and a slot change (a disappearing slot merges its windows into another one).

Growing happens at once. Shrinking waits until nothing has changed for `dynamic.shrink_delay_ms` (default one second, restarted by every evaluation that would shrink): closing an application and opening it again, or moving the only window of the last desktop away for a moment, must not make desktops come and go. `0` shrinks at once.

`create` and `destroy` with `dynamic` set:

- `create` answers `not_applicable`: the new desktop would be empty and spare would remove it again. With `dynamic`, the number of desktops follows the windows.
- `destroy` works (closing a desktop and merging its windows, or removing an empty desktop in the middle), and spare is evaluated in the same operation: what spare adds or removes follows as its own `vdm.desktops` events, with `cause: "spare"`, right after those of the `destroy`. A `destroy` that spare would undo at once (one of the last `s` empty desktops) answers `not_applicable`.

```mermaid
flowchart TD
    t(["windows changed (50 ms debounce),<br/>switch, create, destroy, reload, slots"]) --> e["e = empty desktops at the end"]
    e --> g{"e < spare<br/>and n < max?"}
    g -- yes --> add["add desktop n + 1"] --> e
    g -- no --> s{"e > spare, n > min<br/>and n not shown?"}
    s -- no --> done["nothing to do"]
    s -- yes --> wait["after shrink_delay_ms without changes"] --> rm["remove desktop n"] --> e
```

*Spare evaluation.*

### Adoption and native changes

**At load.** v0.4 adopts existing workspaces with managed ids. With a variable number the plugin first finds the highest desktop `h ≤ max` that has a workspace with windows, or a workspace shown on an output, on any reserved lane, and starts with `n = max(min, h)`; adoption then runs as today (each group starts on the desktop shown by its first slot) and spare is evaluated. Growing up to the windows found was chosen over ignoring them because nothing is persisted: after unloading and loading the plugin, this is how desktops created at runtime come back with their windows. Windows on ids beyond `max` are outside the reserved range and stay untouched, as today.

**At runtime.** Ids from `n + 1` to `max` are not desktops. With `sync_external`, a native change that shows one of them (`hyprctl dispatch workspace 7` with `n = 5`) is not followed, like a change to an id outside the reserved range today, and a rate-limited warning (`beyond_count`) names the desktop the id would be. Windows put there by native commands or by the user's own window rules are not counted by spare. When `n` later reaches that id (`create` or spare), the existing workspace is adopted with its windows. Growing to follow the native change was rejected: it would add the desktops in between, empty, and `switch` never creates desktops either.

### Interaction with the rest

- **switch, next, prev, swipe.** Only desktops `1 … n` are reachable; `switch` to a higher number answers `not_found` and never creates one. `next`, `prev` and swipe wrap between 1 and `n`. With spare the last desktop is the empty one, so swiping to the end reaches a free desktop.
- **move.** A desktop beyond `n` is `not_found`. Moving a window onto the last empty desktop makes spare add another.
- **rename.** Desktops `1 … n`. Renumbering shifts runtime names with their windows: destroying "Web" (2) makes "Code" desktop 2, still called "Code", until the next reload.
- **Groups.** Each group has its own active desktop; renumbering and spare handle the groups one by one, and a desktop shown by any group is never removed by spare.
- **Hot-plug, `max_slots`, lanes.** A new slot gets workspaces `1 … n`; a disappearing slot merges its desktops `1 … n`. Lanes, `max_slots` and output lanes are unchanged; only the upper bound of the id checks moves from `count` to `max`.
- **Transitions.** `create` and `destroy` are queued during transitions like the other commands that change state; their arguments are checked again when they run.
- **`vdm.workspace(desktop, target)`** accepts `1 … max`: it is arithmetic, and is used in window rules for desktops that may not exist yet.
- **Notifications.** With `desktops.notify` on, desktops added or removed (by command or by spare) are notified at info level (`desktop_created`, `desktop_destroyed`).

### Application rules and exec beyond the current number

What an application rule, `vdm.exec` or `vdctl exec` aimed at a desktop that does not exist now does (decided 2026-12-02):

- **Configuration.** `vdm.app_rule{ desktop = d }` is an error only when `d > max`, since that desktop can never exist (today the check is `d > count`). Any `1 ≤ d ≤ max` is accepted, whatever `n` is.
- **Resolution.** While `d > n` the rule falls back to the last desktop, `n`, as a rule whose target slot does not exist falls back to group `main`. It is re-resolved whenever `n` changes, so it reaches desktop `d` as soon as `d` exists. With spare the last desktop is usually the empty one, so the window gets a desktop of its own and spare adds the next.
- **`vdrules`.** A new field `desktop_fallback` (boolean) says the rule uses the last desktop instead of its own; `workspace` already shows where windows go.
- **`exec`.** `desktop = d` with `n < d ≤ max` falls back to `n` in the same way; `d > max` answers `not_found`, as `d > count` does today.

Rejected: creating desktops up to `d` on demand. Opening a window would add desktops as a side effect, leaving empty ones in between, and `switch` deliberately never creates desktops.

### Interface additions

All additions within API version 1 (see [ipc.md](ipc.md#versioning-and-schemas)):

| Interface | Addition |
|---|---|
| `vdctl create [<name…>]` | Add a desktop at the end, optionally named. JSON `{"op":"create","name":"Notes"}`, `name` optional. The answer carries the new number: `{"ok": true, "seq": N, "desktop": 6}`. |
| `vdctl destroy [<n>\|current]` | Remove desktop `n`. `current` is the active desktop of the focused output's group (`main` when the focused output is static or unmanaged). Without an argument, `current`: the desktop being looked at, which is what an options panel or a keybind means; it renumbers the following desktops unless it is the last. JSON `{"op":"destroy","desktop":3}` or `"desktop":"current"`, `desktop` optional. |
| Errors | No new code. `not_applicable`: `create` at `max` or with `dynamic`; `destroy` at `min` or of a spare desktop. `not_found`: `destroy` of a desktop beyond `n`. |
| Lua | Runtime functions `vdm.create(name?)`, returning the new number, and `vdm.destroy(desktop?)`, taking a number or `"current"`. |
| `vdstatus` | New `min`, `max`, `dynamic` (`{ "spare": s, "shrink_delay_ms": t }` or `null`); `count` is `n`; `reserved` ends at `max`. |
| `vdm.desktops` event | Also emitted by create, destroy and spare. New fields `count` (`n`), `cause` (`config`, `rename`, `create`, `destroy`, `spare`) and `desktop` (the desktop created, destroyed or renamed, else `null`). |
| `vdm.desktop` event | New `cause` value `renumber`: the group shows the same windows under another number. Clients treat an unknown cause like `plugin`. |
| `vdrules` | `desktop_fallback` (see above). |
| Command answers | Optional `desktop` in a successful answer. |

Schemas to update together: `vdctl.schema.json` (`create`, `destroy`), `response.schema.json` (`desktop`), `vdstatus.schema.json` (`min`, `max`, `dynamic`), `events.schema.json` (`vdm.desktops` fields, `renumber`), `vdrules.schema.json` (`desktop_fallback`). Documents: `configuration.md` (Desktops table, an example with `dynamic`), `ipc.md` (commands, errors, `vdstatus`, events, Lua functions), and the parts of this document that still say `count` (workspace ids, persistence, configuration reload).

A configuration with GNOME-like desktops:

```lua
vdm.desktops({ min = 1, max = 9, dynamic = { spare = 1 }, names = { "Main", "Web" } })
for i = 1, 9 do
    hl.bind("SUPER + " .. i, function() vdm.switch(i) end) -- not_found until desktop i exists
end
hl.bind("SUPER + CTRL + W", function() vdm.destroy("current") end)
```

### Tests

Unit tests (pure logic in `src/core`):

- `DesktopsConfig`: defaults (`count` only; `min`/`max`; `max = stride − 1`), `count` combined with `min`, `max` or `dynamic`, `dynamic` with `min = max` or without `max`, `spare < 1`, `shrink_delay_ms < 0`, `max ≥ stride`, the 2³¹−1 limit computed with `max`, `names` beyond `max`; `LuaReader` for the new fields and their types.
- `DesktopModel`: `n` clamped by `configure` (down and up); `locate` limited to `n` while `reservedRanges` reaches `max`; `targetDesktop` with `next`, `prev` and `wrap` on `n`; the destroy plan (moves per lane, desktop 1, the last desktop, active desktops of several groups before, at and after `k`, static slots left out, names shifted); the name of a new desktop (configured, already taken, number).
- Spare as a pure function of occupancy, shown desktops, `min`, `max` and `spare`: grow, grow capped by `max`, shrink stopped by a shown desktop and by `min`, empty desktops in the middle kept, `destroy` refused when spare would undo it, `create` refused with `dynamic`.
- Adoption: the starting `n` from the workspaces found (windows beyond `min`, beyond `max`, a shown empty workspace).
- `AppRules`: validation against `max`, fallback to `n` (if accepted). `Commands`: word and JSON forms of `create` and `destroy`, `current`, no argument, bad values.

Smoke tests (nested instance, three outputs):

- `create` and `destroy` round trip: workspaces and rules on every lane, events with consecutive `seq`, answers and events valid against the schemas, `not_applicable` at `min` and `max`.
- Destroy in the middle with windows on two lanes and two groups on different desktops: windows on the new ids, active desktops, names, the focused window, a fullscreen window on a shifted desktop, a window on a special workspace left alone; destroy of desktop 1 and of the last desktop.
- Spare: a window opened on the last desktop adds one; closing it removes it after the delay; a shown empty last desktop stays until its group leaves it.
- Reload keeps `n`; a reload with a lower `max` releases the desktops above it with a warning; a reload with a higher `min` adds desktops.
- Unload and load with windows on desktops beyond `min`: `n` grows to them.
- A native change to an id beyond `n` is not followed.
- An application rule and `exec` aimed at a missing desktop: fallback to the last desktop, re-resolved when `n` grows.

### Tasks

| Task | Content |
|---|---|
| M5-02 | Variable number: `min`, `max`, `dynamic` in `SDesktopsConfig`, `LuaReader` and validation; runtime `n` in `CDesktopModel`, clamped by `configure`; reserved range up to `max`, managed workspaces up to `n`; workspace rules installed and released when `n` changes at the end (no renumbering yet); adoption growing `n`; reload clamp; `vdm.workspace` and application rules validated against `max`. |
| M5-03 | `create` and `destroy`: destroy plan in the model; renumbering in the manager (moves, fullscreen, show, release, rename, focus); events with `cause`; `vdctl` word and JSON forms and Lua functions, so that they can be smoke-tested. |
| M5-04 | Spare: pure evaluation, triggers (window debounce, switches, create, destroy, reload, slots), shrink delay, protection of shown desktops, refusals of `create` and `destroy` with `dynamic`. |
| M5-05 | Interface and documentation: `vdstatus` fields, `vdm.desktops` and `vdm.desktop` additions, the application-rule fallback and `vdrules` field, schemas, `configuration.md`, `ipc.md`, the parts of this document that still say `count`; the full smoke scenarios. |
| M5-06 | Release v0.5: changelog, status notes, version. |

## Docking

*From v0.6. Decided 2026-12-03 with the owner.*

A laptop that moves between a desk, a dock and a meeting room changes its displays several times a day. Three things make that smoother: windows that were moved off a display because it went away go back to it when it returns; closing the lid with external displays connected turns the laptop panel off and picks the layout without it; and one key goes back to the desktop shown before. The workspace id scheme, profile selection and the existing interface do not change; everything below is added to them.

### Windows back on their display

Today, when a slot disappears its windows are merged into the first remaining slot of its group, on the same desktop ([outputs appearing and disappearing](#outputs-appearing-and-disappearing)), and they stay there: after undocking and docking again, the windows of the second monitor are all on the first one. With **restore** (on by default, `vdm.defaults{ restore = false }` turns it off) the plugin remembers, for every window it merges, the display it came from (its **home**), and puts it back when that display gets a slot again.

**Home.** The home is the physical display, not the slot position (decided): a window from `home_2` goes back to `home_2` whatever slot it gets in the new profile, and a different monitor taking the same slot at another desk does not receive it. The display is identified as profiles identify it: by its output declaration when it has one, otherwise by its EDID fields (make, model, serial) when the serial is known (two displays of the same model without a serial could not be told apart), otherwise by its connector. Every slot carries that identity from the moment it is created, because when a slot disappears its display may already be gone.

**Recording.** When `retireLane` merges a lane, every window it moves gets a home: the identity of the slot that disappeared, whether that slot was static, the lane the window was merged into, and, for a floating window, its position and size relative to its output. A window that already has a home keeps it when it is merged again (a second display unplugged afterwards): only its lane is updated. A lane that changes output with its windows (slot binding, a profile giving slot 0 to another display) is not a merge and records nothing: those windows follow their slot, as today.

**Forgetting.** A home lasts while the window stays on the lane it was merged into, on any desktop: moving it to another desktop on the same display keeps it, and restore then uses the desktop it is on. It is dropped when the window closes, and when the window goes to another lane, to an unmanaged workspace or to a special workspace, whoever moves it (a native command, `move`, an application rule): the user put it somewhere else on purpose. Renumbering (`destroy`) moves windows within their lane, so homes survive it. Homes are kept in memory only: like everything else in the plugin, they do not survive a Hyprland restart.

**Restoring.** At the end of a slot change (`syncFromHyprland`), after the new slots have their workspaces and before they show their group's desktop, every window whose home is the identity of a new slot moves there, silently:

- to the desktop it is on now, on the new slot's lane; a static slot takes it on its only workspace, as `move` does;
- floating windows get back their position and size relative to the output, kept inside it;
- tiled windows are placed by the layout, in focus-history order, as in renumbering;
- fullscreen and maximized windows get their mode back, unless the destination workspace already has a fullscreen window;
- a Hyprland window group (tabbed) moves as one;
- the home is then dropped.

A display that comes back disabled (a profile that turns it off, a closed lid) has no slot: its windows stay where they are and keep their home until it gets one. A display that stays connected but changes slot (the output before it in slot order went away) loses its lane, so its windows are merged and, in the same sync, go back to it on its new lane: they stay on their display, on the same desktop. Windows opened while the display was away have no home and never move.

```mermaid
flowchart TD
    gone(["slot of home_2 disappears"]) --> merge["windows merged into the first slot of the group<br/>each remembers: home_2, merged into lane L"]
    merge --> live{"window moved<br/>off lane L?"}
    live -- "yes, or closed" --> forget["home dropped"]
    live -- "no (another desktop on L is fine)" --> back{"home_2 gets<br/>a slot again?"}
    back -- no --> live
    back -- yes --> restore["move to the same desktop on home_2's slot<br/>floating geometry, fullscreen back"]
    restore --> drop["home dropped"]
```

*The life of a home.*

With the owner's configuration: docked at home (`home`: slot 0 `home_1`, slot 1 `home_2`), undocking selects `alone`; slot 1 disappears, its windows are merged into slot 0 (now the laptop panel) and remember `home_2`, while slot 0's own windows move to the panel with their lane. Docking again selects `home`: lane 0 goes back to `home_1` with its windows, and the windows that remember `home_2` go back to slot 1, each on the desktop it is on now.

The `vdm.windows` event follows as for any window move, and when windows go back the plugin issues an info notice (`windows_restored`, "3 windows back on home_2"), with `defaults.notify` like profile changes.

Rejected: keying the home by slot index. At another desk the second slot is a different monitor, and sending windows there was not what "back on their display" means. Also rejected: remembering the placement of every window all the time and re-applying it on every profile change; it would fight the user's own moves, while homes only undo what the plugin itself did.

### Lid

A closed laptop is still a connected display for Hyprland. With the lid closed and external displays connected, the panel should be off and the layout should be the one without it.

**Configuration.** The output declaration of the panel says it has a lid: `vdm.output("embedded", { connector = "eDP-1", lid = true })`. At most one declaration may have `lid = true` (otherwise `field 'lid': only one output can have a lid`). Without it, the lid is ignored, as today.

**Selection with the lid closed.** While the lid is closed and at least one other display is connected, the lid output is removed from the connected set and from every profile, and selection runs as usual on what is left (decided). Existing profiles keep working without new ones: `work` (`work_1`, `work_2`, `embedded`) becomes `work_1`, `work_2`, an exact match; `home`, which lists `embedded` disabled, becomes `home_1`, `home_2`; `home_portable` becomes `portable` alone. Two profiles that become the same set are resolved by the usual rules (first declared); a profile left with no output, such as `alone`, never matches. The panel itself, still connected, gets a disabled monitor rule, like a disabled profile output. Its slot disappears, so its windows are merged and get a home ([above](#windows-back-on-their-display)): opening the lid brings them back.

Rejected: counting the panel as disconnected and choosing only profiles that do not list it. Every layout would need a second profile for the closed lid.

**Only the panel.** With the lid closed and no other display, nothing changes: the plugin never leaves every display off, and suspending on lid close is logind's job (`HandleLidSwitch`; with a dock logind already ignores the lid, `HandleLidSwitchDocked=ignore`).

**Where the state comes from.** Hyprland 0.57 has no plugin event for switches: lid changes only reach its own `switch:` binds. The plugin listens to the input devices directly: every switch device (`Aquamarine::ISwitch`, kept by the input manager in `m_switches`) emits `events.fire` with a type and a state, and the plugin follows those of type `AQ_SWITCH_TYPE_LID`, including devices added later. libinput reports changes, not the state at startup, so at load the plugin reads `/proc/acpi/button/lid/*/state` (`open` or `closed`); where it is missing the lid counts as open until the first event. A manual override covers machines where neither works, and tests: `vdm.lid("closed" | "open" | "auto")` (also `vdctl lid …`), where `auto` goes back to the device. Spike M6-02 (2026-12-03, the owner's laptop, Hyprland 0.57): the panel's lid is a libinput switch device ("Lid Switch", ACPI `PNP0C0D`) that Hyprland keeps in `g_pInputManager->m_switches` (`hyprctl devices` lists it under "Switches"); `Aquamarine::ISwitch::events.fire` is a public signal that any number of listeners can follow, so the plugin needs no hook, and devices added later arrive through the backend's `events.newSwitch`, which the plugin follows next to Hyprland's own listener; `/proc/acpi/button/lid/LID/state` reads `state:      open`. Not verified in the spike: an actual close of the lid (it cannot be done remotely), left to the try on real hardware (M6-08); the manual override covers a machine where the events do not arrive.

**Changes.** A lid change is handled like a change of the connected set: it goes through the hot-plug debounce, drops a forced profile, and applies the new selection in one go. Opening and closing quickly (less than `debounce_ms`) does nothing.

### Back to the previous desktop

Each group remembers its **previous desktop**: the active desktop before the last change, whoever made it (`switch`, `next`, `prev`, swipe, a native change, `focus_window`).

- `switch("last")` (and `vdctl switch last`) switches the group to its previous desktop, so the same key goes back and forth between two desktops. Without a previous desktop it does nothing and succeeds, like switching to the desktop already shown.
- `vdm.desktops{ back_and_forth = true }` (off by default, decided) makes `switch(d)` to the desktop already shown go to the previous one instead, as in i3: the same `SUPER + 3` goes to desktop 3 and back. It applies to `switch` with a number only, not to `next`, `prev`, swipe or native changes.
- Renumbering keeps it pointing at the same windows: a previous desktop after the destroyed one moves down by one, the destroyed one becomes the one its windows went to (`max(k − 1, 1)`). A previous desktop removed by spare or by a reload that lowers `max` is cleared.

The `vdm.desktop` event already carries `previous`; queries add it per group.

### Interface additions

All within API version 1:

| Interface | Addition |
|---|---|
| `vdm.defaults` | `restore` (boolean, default `true`). |
| `vdm.output` | `lid` (boolean, default `false`; at most one output). |
| `vdm.desktops` | `back_and_forth` (boolean, default `false`). |
| `vdctl switch last` | The group's previous desktop. JSON `"desktop": "last"`. |
| `vdctl lid <closed\|open\|auto>` | Override the lid state, or follow the device again. JSON `{"op":"lid","state":"closed"}`. `not_applicable` without a lid output. |
| Lua | `vdm.switch("last")`; runtime function `vdm.lid(state)`; Lua event `vdm.lid.changed(closed)`. |
| `vdstatus` | Groups get `previous` (number or `null`); new `lid`: `{ "output": "embedded", "closed": true, "source": "device" \| "acpi" \| "manual" }`, or `null` without a lid output. |
| `vdwindows` | Windows get `home`: the identity of the display they will go back to (declaration name, or connector for unknown displays), or `null`. |
| `vdprofile` | The lid output reports `lid_closed`; selection reflects the reduced connected set. |
| `vdm.lid` event | `{ "closed": true, "source": … }`, when the lid state the plugin uses changes. |
| Notices | `windows_restored` (info, follows `defaults.notify`); the profile notice says when the lid is closed. |

Schemas to update together: `vdctl.schema.json` (`last`, `lid`), `vdstatus.schema.json` (`previous`, `lid`), `vdwindows.schema.json` (`home`), `events.schema.json` (`vdm.lid`). Documents: `configuration.md` (the three options, a docking example), `ipc.md` (commands, queries, events, Lua), this document ([outputs appearing and disappearing](#outputs-appearing-and-disappearing), [persistence](#persistence)), and the line in [why the plugin manages displays](#why-the-plugin-manages-displays) that leaves lid handling out of the first version.

Clients: the Yoke Plugin `io.github.davboot01.hyprland-vdm` passes `"last"` through `desktops.switch` and `home` through `desktops.windows`; yk-qshell's overview can mark windows that will go back to another display. Both are follow-ups in their own repositories.

A configuration that uses all three:

```lua
vdm.defaults({ restore = true })            -- the default
vdm.desktops({ min = 3, max = 9, back_and_forth = true })
vdm.output("embedded", { connector = "eDP-1", lid = true })
hl.bind("SUPER + grave", function() vdm.switch("last") end)
```

### Tests

Unit tests (pure logic in `src/core`):

- Homes as a pure book: recording on merge (a second merge keeps the first home and updates the lane), forgetting (closed, moved to another lane, unmanaged or special workspace; kept on another desktop of the same lane), renumbering, the restore plan for a set of new slots (identity matching, static slots, the current desktop, nothing for windows without a home).
- Slot identity: declaration, EDID, connector.
- Selection with the lid closed: the lid output removed from the connected set and from profiles; the owner's profiles (`work`, `home`, `home_portable`, `alone`); only the panel connected; two profiles reduced to the same set.
- Previous desktop: set by every kind of change, `last` with and without one, `back_and_forth`, renumbering, spare and reload clearing it.
- `LuaReader` and validation: `restore`, `lid` (type, more than one), `back_and_forth`; `Commands`: `switch last`, `lid` word and JSON forms.

Smoke tests (nested instance, headless outputs):

- Remove an output with windows on two desktops, add it back: the windows return to their desktops on it, floating geometry and a fullscreen window included; a window moved by hand in between stays; a window closed in between causes no error; `restore = false` keeps today's behaviour.
- Two outputs removed one after the other and added back in the other order.
- A profile that disables an output and one that enables it again.
- `vdctl lid closed` with a lid output and another output: the profile without the panel, the panel's windows merged; `vdctl lid open`: back, with its windows; `lid closed` with the panel alone changes nothing. (The nested instance has no lid device: the device path is covered by the spike and by a try on real hardware.)
- `switch last` and `back_and_forth`, across a destroy.

### Tasks

| Task | Content |
|---|---|
| M6-02 | Spike: lid switch events reaching a plugin in Hyprland 0.57 (switch devices, `events.fire`, devices added later, state at startup, `/proc/acpi`), on the owner's laptop. |
| M6-03 | Previous desktop: model, `switch last`, `back_and_forth`, renumbering and clearing, `vdstatus.groups[].previous`. |
| M6-04 | Homes: slot identity, recording in `retireLane`, forgetting on window events, the pure book and its unit tests. |
| M6-05 | Restore on slot changes: the moves, floating geometry, fullscreen, groups, focus order, notice, `vdwindows.home`, `restore` option. |
| M6-06 | Lid: `lid` declaration, selection with the lid closed, device listener and `/proc/acpi`, override (`vdctl lid`, `vdm.lid`), `vdm.lid` event and Lua event, `vdstatus.lid`. |
| M6-07 | Interface and documentation: schemas, `configuration.md`, `ipc.md`, this document; the full smoke scenarios. |
| M6-08 | Release v0.6: changelog, try on real hardware (dock, lid), version. |

## Sessions

*From v0.7. Decided 2026-12-03 with the owner.*

Until v0.6 the plugin keeps nothing across a Hyprland restart: every group starts on desktop 1, a variable number of desktops starts at `min`, runtime names, the previous desktop, a forced profile and a lid override are lost, and applications reopened after a reboot land wherever Hyprland puts them. A laptop restarts often enough for that to matter. With **sessions** (on by default, `vdm.defaults{ persist = false }` turns them off) the plugin writes its state to a file and reads it back when it loads: the desktops come back as they were, and the applications that open again go back to the desktop and the display they were on.

### What is kept

| State | After a Hyprland restart | After a plugin reload in the same Hyprland |
|---|---|---|
| Active desktop of each group | restored | adopted from what the outputs show, as today |
| Previous desktop of each group | restored | restored |
| Number of desktops (with `min` and `max`) | restored, within the configured bounds | restored |
| Desktop names given at runtime (`rename`, `create`) | restored | restored |
| Forced profile | restored if it applies to the connected displays | restored if it still applies |
| Lid override (`vdctl lid closed\|open`) | restored | restored |
| Homes of windows ([windows back on their display](#windows-back-on-their-display)) | not applicable: the windows are new | restored for the windows still open |
| Places of windows (below) | pending until used | not needed: the windows are still there |

The two cases are told apart by the instance signature (`HYPRLAND_INSTANCE_SIGNATURE`) recorded in the file: the same signature is a plugin reload, a different one is a restart. A plugin reload already adopts workspaces and windows ([load](#load)); the file adds what adoption cannot see.

### The session file

The file is `$XDG_STATE_HOME/hyprland-vdm/session.json` (`~/.local/state/hyprland-vdm/session.json` by default), JSON with a format version. It holds the instance signature, when it was written, the plugin version, the desktops (number and runtime names), the groups (name, active, previous), the forced profile, the lid override, the homes (window address, display identity, lane, floating geometry, fullscreen mode) and the places.

**Writing.** The plugin writes the file one second after the last change to anything it holds (a switch, a rename, a desktop created or destroyed, a window opened, closed or moved, a profile forced, the lid overridden, a home recorded or dropped), and when it is unloaded. It writes a temporary file and renames it over the old one, so the file is never half written; a Hyprland crash loses at most the last second. Nothing is written while the plugin waits for its first valid configuration, so a broken configuration at startup cannot overwrite a good session.

**One instance at a time.** Several Hyprland instances can run for one user (the nested instance of the smoke tests is one). When the file was written by another instance that is still running (its lock in `$XDG_RUNTIME_DIR/hypr/<signature>/` names a live process), the plugin neither reads nor writes it, and says so once with a warning. The smoke tests run their instance with a `XDG_STATE_HOME` of their own.

**A file that cannot be used.** A file that cannot be read, is not valid JSON, or has a newer format version is ignored with a warning (`session_ignored`) and renamed to `session.json.bad`; the plugin starts as without a file. Values that no longer fit the configuration are adjusted, not refused: a number of desktops outside `[min, max]` is clamped, a group that the selected profile does not have is skipped, a forced profile that no longer exists or does not apply is dropped, an override of a lid that is no longer declared is dropped.

### Restoring the desktops

At the first setup after load, once the configuration is valid and the profile is selected, and before the groups show their desktop:

- the number of desktops is set (clamped to the bounds; spare desktops are evaluated afterwards as usual), and the runtime names are applied by position to the desktops that exist;
- every group found in the file gets back its active and previous desktop, when they exist; the others start as today;
- the forced profile and the lid override are restored, and selection runs again if they change it;
- after a plugin reload, homes are restored for the windows that are still open and still on the lane they were merged into.

A configuration reload afterwards behaves as today: runtime names are dropped, the number of desktops is clamped. With a fixed `count`, the number of desktops is the configuration's and only names, groups and choices are restored.

### Windows reopened in their place

At every write, each window on a managed workspace is saved as a **place**: its class, its initial title, the desktop it is on, the identity of its display (as for homes: declaration, else make, model and serial, else connector), whether its slot is static, its floating position and size relative to the output, its fullscreen mode, and its position in the focus history. Windows on special and unmanaged workspaces are not saved.

After a restart the places of the previous session are **pending**. When a window opens it takes a pending place:

- one with the same class and the same initial title, if there is one (two browser profiles, or a terminal opened on a given directory, are told apart);
- otherwise the first one with the same class, in the order the places were saved (focus history first);
- otherwise none: the window opens as today.

Each place is used once (decided: a place lasts until a window takes it, however long after the restart). Places not yet used are written back into the file at every write, so they also survive further restarts; `vdctl session forget` drops them. A place belongs to a display, not to a slot: after a restart with the displays in another slot order, the window goes to the slot its display has now.

**Opening in place.** As for [application rules](#native-window-rules), the window must appear directly in its place, without flicker: for every pending (class, initial title) pair, and for every class, the plugin installs a native window rule whose `workspace` effect is the first pending place of that key, silent. When a window opens, the plugin marks its place as used and points the rule at the next pending place of the key, or removes it. When several windows of the same key open within the same moment (an autostart that opens four terminals), the second may land on the first's place before the rule moves on; the plugin then moves it, silently, to its own place.

**Where.** The place's display is resolved to its slot now, on the place's desktop (a static slot has only its own workspace). When that display has no slot (not connected, disabled, or the lid closed), the window opens on the same desktop on the first slot of group `main` and gets a home, so [restore](#windows-back-on-their-display) brings it to its display when that display returns. A desktop that no longer exists falls back to the last one, as application rules do. Once the window is mapped, a floating window gets its position and size back, kept inside the output, and a fullscreen window its mode, unless the workspace already has a fullscreen window.

**Precedence.** Exec rules (`vdm.exec`) win over places, and places win over application rules and the user's window rules: a place is where the user last had that window, which is more recent than the configuration; and it applies once. Windows opened beyond the saved ones follow the application rules as today.

Rejected: matching windows by process or command line (not stable across restarts, and many applications run through a launcher); restoring the windows by launching their applications (that is the autostart's job, and the plugin cannot know how to start them); keeping places only for a few minutes after start (the owner chose "until used").

```mermaid
flowchart TD
    save(["write: windows on managed workspaces"]) --> place["place: class, initial title, desktop,<br/>display, floating geometry, fullscreen"]
    place --> restart{"Hyprland<br/>restarted?"}
    restart -- "no (plugin reload)" --> adopt["windows still open: nothing to do"]
    restart -- yes --> pending["places pending, native rules installed"]
    pending --> open(["a window opens"]) --> match{"pending place:<br/>same class and initial title,<br/>else same class?"}
    match -- no --> today["opens as today"]
    match -- yes --> where{"display has<br/>a slot?"}
    where -- yes --> there["opens on its desktop on that display"]
    where -- no --> home["opens on the same desktop on group main,<br/>with a home"]
    there & home --> used["place used; rule moves to the next one"]
```

*Places, from one session to the next.*

### What Hyprland 0.57 gives (spike)

Checked on 2026-12-03 in a nested instance:

- **Initial title.** `CWindowMetadata::initializeOnFirstMap` sets the initial class and title before window rules are evaluated: a native rule with `initial_title` places the window on its first map (a `kitty --title two` opened on workspace 4 through `initial_title = "two"`, its sibling `--title one` where Hyprland put it). The plugin reads both through `metadata().initialAppID()` and `initialTitle()`.
- **Instance signature.** It is not in the process environment at startup; the plugin reads `g_pCompositor->m_instanceSignature`.
- **A running instance.** `$XDG_RUNTIME_DIR/hypr/<signature>/hyprland.lock` holds the process id on its first line and the Wayland socket on the second; directories of instances that are gone stay behind, so an instance counts as running only if that process exists and is Hyprland.
- **Exit.** When Hyprland exits (`hl.dsp.exit()`), the plugin system unloads every plugin, so the plugin's unload runs and can write the file a last time.
- **Smoke tests.** `XDG_STATE_HOME` exported before `dbg/run_nested.sh` reaches the nested instance, so a test can exit it and start a new one on the same state directory.

### Interface additions

All within API version 1:

| Interface | Addition |
|---|---|
| `vdm.defaults` | `persist` (boolean, default `true`). `false`: no file is read or written; an existing file is left as it is. |
| `vdctl session <save\|forget>` | `save` writes the file now; `forget` drops the pending places. JSON `{"op":"session","action":"save"}`. `not_applicable` with `persist = false`. |
| Lua | `vdm.session(action)`, as `vdctl session`. |
| `vdsession` (new query) | The session: `file`, `writable`, `saved_at`, how the plugin started (`restored`: `restart`, `reload` or `null`), and the pending places with the workspace each would use now. |
| `vdstatus` | `session`: `{ "file", "saved_at", "pending" }`, or `null` with `persist = false`. |
| `vdm.session` event | `{ "restored": "restart" \| "reload", "pending": n }` when the plugin restored a session; `restored: null` when a place was taken or the places were forgotten. |
| Notices | `session_restored` (info, follows `defaults.notify`: "session restored: desktop 3, 7 windows waiting for their place"); `session_ignored` (warning); `session_not_written` (error, a write failed). |

Schemas to update together: `vdctl.schema.json` (`session`), `vdstatus.schema.json` (`session`), a new `vdsession.schema.json`, `events.schema.json` (`vdm.session`). Documents: `configuration.md` (`persist`), `ipc.md`, this document ([overview](#overview), [unload and restart](#unload-and-restart)).

Clients: the Yoke Plugin can pass `session` in `desktops.status`; nothing is needed for the rest.

### Tests

Unit tests (pure logic in `src/core`):

- The session as JSON: a round trip, an unknown or newer format version, a broken file, missing fields.
- Restoring the desktops: the count clamped, names by position, groups missing from the profile, a forced profile that no longer applies, a lid override without a lid output, fixed `count`.
- Places: matching by class and initial title, by class in saved order, each used once, a burst of windows of the same key, places written back, the target for a display without a slot (with a home) and for a desktop that no longer exists.

Smoke tests (nested instance, `XDG_STATE_HOME` of its own):

- Switch, rename, create a desktop, force a profile, override the lid; restart the nested Hyprland with the same state directory: everything is back.
- Windows of three classes on several desktops and outputs, two with the same class and different initial titles, one floating and one fullscreen; restart; open them again: each is on its desktop and output, the floating one at its geometry. A window of a class with no place opens as today.
- A place whose output is not connected: the window opens on group `main` with a home, and goes to its output when it is added.
- Plugin reload in the same instance: desktops, names and homes kept.
- `persist = false`; a broken file (renamed to `.bad`); a file owned by another running instance (left alone).

### Tasks

| Task | Content |
|---|---|
| M7-02 | Spike: the initial title at window-rule time and in the open event; the instance signature and the lock of a running instance; whether unload runs when Hyprland exits; restarting the nested instance with the same state directory. |
| M7-03 | The session file: model, JSON with version, atomic write, ownership by instance, unit tests. |
| M7-04 | Writing: change tracking, the one-second delay, unload, `persist`. |
| M7-05 | Restoring the desktops: count, names, groups, forced profile, lid override; homes after a plugin reload. |
| M7-06 | Places: the pure book (saving, matching, using once), native rules and their updates, bursts, target resolution with homes, geometry and fullscreen, `vdctl session forget`. |
| M7-07 | Interface and documentation: `vdsession`, `vdstatus.session`, the event and notices, schemas, `configuration.md`, `ipc.md`, this document; the smoke scenarios. |
| M7-08 | Release v0.7: changelog, a try on the owner's laptop (reboot with the usual applications), version. |

## Capturing a layout

*From v0.8. Decided 2026-12-04 with the owner.*

Writing a profile by hand means reading EDID strings, modes with their exact refresh rate, scales and pixel positions, and getting the arithmetic of the positions right. `vdprofile identify` already prints the `vdm.output` lines; the rest is still typed. With **capturing**, the user arranges the displays of a desk with any tool (wdisplays, wlr-randr, `hyprctl`), and the plugin prints the `vdm.profile` for that arrangement, with the declarations it needs, ready to paste into `hyprland.lua`.

Decided with the owner:

- **The result is text to paste.** The plugin never writes the user's files and keeps no profiles of its own: the configuration stays the only source of truth, as for every other declaration. Rejected: profiles saved by the plugin and applied by themselves, as GNOME does with `monitors.xml` (two sources of truth, and a profile the configuration cannot see); a generated Lua file loaded by `hyprland.lua` (the plugin would write into the configuration).
- **Arranging is done with any tool, in an editing mode.** The plugin's monitor rules and other tools override each other, and the plugin warns when an output is not where its profile put it. `vdctl layout edit` suspends the plugin's displays handling until the arrangement is captured and the configuration reloaded, or `vdctl layout cancel`.
- **Slots go from left to right.** The outputs of the captured profile are ordered by position, so slot 0 is the leftmost display, as one expects looking at the desk.

### The editing mode

`vdctl layout edit` (also `vdm.layout("edit")`) starts the mode; without output or profile declarations it is `not_applicable`, since Hyprland's own monitor configuration applies and there is nothing to suspend. While it lasts the plugin:

- applies no selection: its monitor rules stay as they are, and a configuration change of its own (forcing a profile) is refused with `not_applicable`;
- does not warn about outputs that are not where its rules put them (`output_management_override`);
- keeps the desktops and workspaces as they are: moving, scaling or rotating a display changes nothing in them. A display turned off loses its slot, as when it is unplugged: its windows wait for it on another slot ([windows back on their display](#windows-back-on-their-display)) and go back when a profile turns it on again or the editing is cancelled. Freezing the slots instead was rejected: the model would keep a slot whose output Hyprland no longer shows.

The user then moves, scales, rotates, mirrors or turns off displays with any tool: wlr-output-management clients (wdisplays, wlr-randr) override the plugin's rules, and `hyprctl eval 'hl.monitor{…}'` replaces the rule for that output. nwg-displays does not work with a Lua configuration ([spike](#what-hyprland-057-gives-spike-1)).

The mode ends:

- with a **configuration reload**, the normal way after pasting the captured profile: selection runs with the new configuration;
- with `vdctl layout cancel` (also `vdm.layout("cancel")`): selection runs again and the outputs go back to the active profile;
- with a **change of the connected set** or of the **lid**: the arrangement no longer describes the displays connected, so the mode is cancelled and the change is handled as usual, with a notice.

The mode is not kept in the session: a restart of Hyprland or of the plugin ends it. It shows in `vdprofile` (`editing`), in the `vdm.profile` event and in a notice (`layout_editing`, info, following `defaults.notify`: "display layout: editing; arrange the displays, then run 'hyprctl vdprofile capture <name>'").

Capturing does not require the mode: `vdprofile capture` reads the outputs as they are, so a layout set with `hyprctl` before can be captured too.

### What is captured

`vdprofile capture <name>` (also `vdm.capture(name)`, which returns the text) reads every connected display as Hyprland shows it now and prints:

1. a `vdm.output(...)` line for every display no declaration recognises, as `identify` prints it, with the display's current mode, scale and transform (and `vrr` when it is on);
2. a `vdm.profile(name, { outputs = { … } })` block.

Each profile entry names the display's declaration and gives:

- `position`, always explicit (`"XxY"`), in logical pixels as Hyprland reports it;
- `mode`, `scale`, `transform` and `vrr` only where the current value differs from the declaration's, so that a profile does not repeat what the declaration already says. Two cases cannot be compared and are always written: a declaration with `scale = "auto"` (the plugin cannot know which scale auto picks), and a mode `highres` or `highrr`; a mode `preferred` is left out only when the current mode is the display's preferred one;
- `disabled = true` for a connected display that is off;
- `mirror_of` for a display that mirrors another, naming the other's declaration.

The entries are ordered from left to right: the enabled, non-mirroring displays by their `x`, then by their `y` (a display above another comes first); then the mirroring displays; then the disabled ones.

Modes are printed with the refresh rate to two decimals, as Hyprland lists them (`2560x1440@59.95`), so that the rule picks the same mode again; scales in the shortest form that reads back as the same number (`1.25`, `1.3333333333333333`).

**With the lid closed** the laptop panel is left out of the arrangement, as selection leaves it out ([lid](#lid)): nothing is known of where it would go. When the captured profile replaces one that lists the panel, the panel's entry is kept as it was, at its place in the order, so that the profile still works with the lid open; otherwise the panel is left out. A comment line says which.

**Groups, static outputs and extras.** A layout says nothing about desktop groups. When `name` is a declared profile, the entries keep the `group` and `static` of that profile's entries for the same declaration, and the profile keeps its `extra`; the text then starts with a comment saying it replaces that profile. Otherwise every output is in group `main` and no `extra` is written.

**Warnings,** printed as comment lines at the top (and in `warnings` in JSON):

- another profile, declared before, already matches exactly the same displays: the first exact match in declaration order wins, so the new profile must replace it or go before it;
- a display is recognised by a declaration that other connected displays also match (twins without serial): the captured profile is ambiguous;
- a display reports no EDID data and gets a `connector` selector: it is recognised only on that port.

An example, at the home desk with the panel turned off and the two monitors swapped with wdisplays (`home_1` and `home_2` are declared without a scale, so it is written):

```lua
-- replaces profile "home"
vdm.profile("home", { outputs = {
    { output = "home_2", position = "0x0", scale = 1 },
    { output = "home_1", position = "2560x0", scale = 1 },
    { output = "embedded", disabled = true },
}, extra = { action = "mirror", mirror_of = "home_1" } })
```

```mermaid
sequenceDiagram
    participant U as User
    participant T as wdisplays / hyprctl
    participant P as hyprland-vdm
    participant C as hyprland.lua
    U->>P: vdctl layout edit
    P-->>U: notice: editing
    U->>T: move, scale, turn off displays
    T->>T: outputs change (the plugin does not interfere)
    U->>P: vdprofile capture home
    P-->>U: vdm.output and vdm.profile text
    U->>C: paste the text
    U->>P: configuration reload
    P->>P: editing ends, selection with the new profile
    Note over P: same layout, now from the configuration
```

*Capturing the layout of a desk.*

### After the editing

Leaving the mode puts the plugin's rules back in charge. What remains of the tools used depends on the tool (spike M8-02, below):

- a client that applies a configuration and exits (wlr-randr, wdisplays once closed) leaves no override: after a reload with the captured profile the outputs are already where the profile puts them, and after `cancel` they go back to the active profile;
- a client that stays connected (wdisplays while it is open, kanshi) keeps overriding the plugin's rules until it exits; after `cancel` the existing `output_management_override` warning names the output that is not where the profile puts it;
- `hyprctl eval 'hl.monitor{…}'` replaces every rule for that output, the plugin's included; leaving the mode installs the plugin's rules again, and a reload restores the configuration's own.

### What Hyprland 0.57 gives (spike)

Checked on 2026-12-04 in Hyprland v0.57.2's sources and in a nested instance (in the test container, under headless mutter):

- **Output management lives as long as its client.** The state a wlr-output-management client sets is kept in that client's manager object (`COutputManager::m_monitorStates`) and erased with it when the client disconnects. While it exists, `CMonitorRuleManager::get()` overrides the matching rule with it; afterwards the outputs stay where they are until the rules are applied again. In the nested instance: `wlr-randr` moved, turned off, scaled (1.25) and rotated outputs and exited, and the plugin's next apply put them back; `kanshi` kept its position over the plugin's rules while it ran, and lost it when it exited.
- **`hl.monitor` at runtime replaces the plugin's rule.** `hyprctl eval 'hl.monitor{…}'` goes through `CMonitorRuleManager::add()`, which removes every rule with the same output name, the plugin's and the configuration's, before appending its own. The output moves at once; the plugin's next apply appends its rule again and wins; a reload rebuilds every rule.
- **No `hyprctl keyword`.** Hyprland 0.57 with a Lua configuration has no `keyword` command. nwg-displays applies a layout by writing a hyprlang `monitors.conf` and reloading, which a Lua configuration does not read: it is not usable to arrange the displays (not tried with the tool itself). wdisplays and wlr-randr use output management and work.
- **Modes.** Among the modes of the requested size Hyprland picks the one with the closest refresh rate, within 1 Hz, and lists modes as `WxH@R.RRHz`. Printing the current mode as `WxH@R.RR` (two decimals) therefore selects the same mode again. `hyprctl monitors` reports `width` and `height` in pixels of the mode; the plugin reads the mode's pixel size and refresh rate (`m_pixelSize`, `m_refreshRate`) and the logical position.
- **Scales** are printed in the shortest form that reads back as the same number (`1.25`, `1.3333333333333333`), so the rule gets the scale Hyprland uses now.

### Interface additions

All within API version 1:

| Interface | Addition |
|---|---|
| `vdctl layout <edit\|cancel>` | Start or end the editing mode. JSON `{"op":"layout","action":"edit"}`. `cancel` without the mode is `not_applicable`. A new op rather than words of `vdctl profile`, whose argument is a profile name. |
| `vdprofile capture <name>` | The captured profile as text. In JSON: `{"lines": [...], "warnings": [...]}`. `name` must be a valid profile name. |
| Lua | `vdm.layout(action)`, as `vdctl layout`; `vdm.capture(name)` returns the text. |
| `vdprofile` | `editing` (boolean). |
| `vdm.profile` event | `editing` (boolean), and posted also when the mode starts or ends. |
| Notices | `layout_editing` (info, follows `defaults.notify`); `layout_edit_cancelled` (info, always shown: the connected set or the lid changed, and an arrangement not yet captured is lost). |

Schemas to update together: `vdctl.schema.json` (`layout`), `events.schema.json` (`vdm.profile.editing`), and a new `vdprofile.schema.json` (the query has none yet), covering `vdprofile`, `identify` and `capture`. Documents: `configuration.md` (a section on capturing, and step 2 of [migrating from kanshi](configuration.md#migrating-from-kanshi)), `ipc.md`, this document.

Clients: the Yoke Plugin can offer "edit layout" and "capture" next to the profile list; nothing is needed for the rest.

### Tests

Unit tests (pure logic in `src/core`, fed with recorded `hyprctl monitors -j` data):

- Ordering: left to right by `x` then `y`, mirrors and disabled outputs after; a vertical display above another.
- Declarations: reused when a display is recognised, new `vdm.output` lines for unknown ones, EDID or connector.
- Overrides: only the fields that differ from the declaration; modes and scales printed as Hyprland lists them.
- Disabled, mirroring and lid-closed outputs.
- An existing profile with the same name: `group`, `static` and `extra` kept, the "replaces" comment.
- Warnings: an earlier exact match, twins, connector selectors.
- The text is valid Lua that the plugin's own readers accept, and its selection reproduces the captured layout (round trip through `Selection`).

Smoke tests (nested instance):

- `layout edit`, move and turn off outputs with `hyprctl eval 'hl.monitor{…}'`, no `output_management_override` warning; `vdprofile capture`; write the text into the test configuration; reload: the new profile is selected as an exact match and the outputs are where they were captured, with no modeset beyond the reload's.
- `layout cancel`: the outputs go back to the active profile.
- A hot-plug (an output added) during the mode: the mode is cancelled with `layout_edit_cancelled`, selection runs.
- `vdctl profile <name>` during the mode is refused.
- `wlr-randr` during the mode (moves an output and exits): captured like `hl.monitor`, no warning; after `cancel` the output is back.

### Tasks

| Task | Content |
|---|---|
| M8-01 | Design: this section. |
| M8-02 | Spike: in Hyprland 0.57, moving outputs with wlr-randr and kanshi (output management), with `hyprctl eval 'hl.monitor{…}'`, and whether nwg-displays works with a Lua configuration; whether an output-management override lasts after the client exits, and what clears it; how modes (refresh) and scales must be printed for a rule to pick them again. `wlr-randr` in the test image. |
| M8-03 | Capture, the pure part: model of the current outputs, ordering, declarations and overrides, disabled, mirrors, lid, an existing profile's groups and extra, warnings, Lua text; unit tests with the round trip. |
| M8-04 | The editing mode: suspending selection and the override warning, ending on reload, cancel, hot-plug and lid; notices and event. |
| M8-05 | Interface and documentation: `vdprofile capture`, `vdctl layout`, Lua functions, `vdprofile.editing`, schemas (the new `vdprofile` one), `configuration.md`, `ipc.md`, this document; the smoke scenarios. |
| M8-06 | Release v0.8: changelog, a try at the owner's desks (home and work), version. |

## Desktop properties

*Planned for v0.9. Decided 2026-12-05 with the owner.*

Every desktop looks the same today: the layout, the gaps and the decorations are Hyprland's global ones. With **desktop properties** a desktop has its own: a `Code` desktop tiled with `master`, a `Media` desktop without gaps or borders, a wallpaper for each desktop. The properties go with the desktop: switching shows them on every output of the group at once.

Decided with the owner:

- **What a desktop can have:** a layout and its options, gaps and border size, decorations (rounding, shadow, decorations off), and a wallpaper.
- **Declared with `vdm.desktop(n, spec)`**, one call per desktop, with defaults for every desktop in `vdm.desktops`. Rejected: a table of properties inside `vdm.desktops` (one long declaration, and the desktop's number far from what it gets).
- **Changed at runtime until the next reload**, as renaming: `vdctl desktop`, the Lua function, the options bubble of yk-qshell.
- **The plugin does not set the wallpaper.** It declares the wallpaper of every output in its state and in an event, `vdm.wallpapers`, and a script applies it with the tool the user has (hyprpaper, swww, swaybg, a shell). The repository carries an example script for hyprpaper, `contrib/wallpaper/`. Rejected: the plugin talking to hyprpaper itself (a dependency on a program and its IPC, which changed in hyprpaper 0.8, and nothing for users of other tools).

### Declaring the properties

```lua
vdm.desktops({ min = 3, max = 9, names = { "Main", "Web", "Code", "Chat", "Media" },
    layout = "dwindle", wallpaper = "~/Pictures/Wallpapers/default.jpg" })   -- defaults
vdm.desktop(3, { layout = "master", layout_opts = { orientation = "left" } })
vdm.desktop(5, { gaps_in = 0, gaps_out = 0, border_size = 0, no_rounding = true,
    wallpaper = "~/Pictures/Wallpapers/cinema.jpg" })
```

| Field | Type | Meaning |
|---|---|---|
| `layout` | string | Hyprland's tiled layout: `dwindle`, `master`, `scrolling`, or one a layout plugin registers. |
| `layout_opts` | table | The layout's options by name (`orientation` for master, `direction` for scrolling), string, boolean or number values. |
| `gaps_in`, `gaps_out` | number or string | As Hyprland takes them: one number, or `"top right bottom left"`. |
| `border_size` | integer | Border width in pixels. |
| `no_rounding`, `no_shadow`, `decorate` | boolean | Rounding off, shadow off, decorations on or off. |
| `wallpaper` | string | Anything the wallpaper script understands, usually a path; a leading `~/` is expanded. The plugin does not read it. |

The field names are those of Hyprland's `hl.workspace_rule`, so a user who knows one knows the other. `vdm.desktop` can be called only from the configuration file, after `vdm.desktops`, at most once per desktop, for `1 ≤ n ≤ max`: a desktop that does not exist yet (above the current number) gets its properties when it is created. Unknown fields and wrong types are configuration errors, as everywhere. A field not set anywhere is left to Hyprland: the plugin sets in its rule only the fields a desktop has.

**Resolution**, field by field: the value set at runtime, else the desktop's `vdm.desktop`, else the default in `vdm.desktops`, else none (Hyprland's). Static slots have no desktop: their workspace gets the defaults only.

### How they are applied

The plugin already owns a workspace rule for every workspace of every active lane ([persistence](#persistence)): `persistent`, `monitor`, `default_name`. The properties of desktop `d` are written into the rules of desktop `d`'s workspaces on every lane, so Hyprland applies them by itself, on every output, whether the workspace is shown or not:

- **gaps, border and decorations** are read from the rule whenever Hyprland lays the workspace out;
- **the layout** is chosen from the rule when the workspace is created, and changed by `updateWorkspaceLayouts`, which moves the windows into the new layout.

After changing its rules the plugin schedules Hyprland's refresh of layouts and windows, once per change however many rules it touched.

The rules are rewritten after every reload (as today), when a desktop is created, and when one is removed: **the properties follow the desktops' windows**, as names do. When desktop `k` is destroyed and `k + 1 … n` become `k … n − 1`, the properties set by `vdm.desktop` and at runtime shift down with them; the defaults stay. A user workspace rule on a single id of the reserved range is already overridden with a warning; rules with selectors (`w[tv1]`, `f[1]`, as for smart gaps) are merged by Hyprland with the plugin's, and the desktop's fields win ([spike](#what-hyprland-057-gives-spike-2)).

### Runtime changes

`vdctl desktop <n> set <field>=<value>…` and `vdctl desktop <n> reset [<field>…]` (`current` for the active desktop of the focused output's group), in JSON `{"op":"desktop","desktop":n,"set":{…}}` and `{"op":"desktop","desktop":n,"reset":[…]}` (an empty list resets every field). Lua: `vdm.set_properties(n, spec)` and `vdm.reset_properties(n, fields)`. A value set at runtime lasts until the next reload and is kept in the session, as runtime names; `reset` drops it, so the configured value applies again. Values are checked as in the configuration; a wrong one is `bad_argument`. Never queued: a change while outputs settle is applied to the rules at once and to the workspaces when they exist.

### Wallpapers

The wallpaper of an output is the wallpaper of the desktop it shows, or the defaults' for a static slot, or none. It changes when a group switches, a desktop's wallpaper changes (runtime, reload), the slots change (hot-plug, a profile), or the desktop shown is renumbered. Every time the wallpaper of at least one output changes, the plugin posts **`vdm.wallpapers`** with every managed output; it also posts it once after loading. Each of those changes is announced by another event (`vdm.desktop`, `vdm.desktops`, `vdm.layout`, `vdm.profile`, `vdm.ready`), so the plugin computes the list after every event it posts and compares it with the last one sent, instead of tracking every cause:

```json
{"v":1,"seq":42,"outputs":[
  {"connector":"DP-4","output":"home_1","desktop":3,"wallpaper":"/home/u/Pictures/Wallpapers/code.jpg"},
  {"connector":"eDP-1","output":"embedded","desktop":null,"wallpaper":null}]}
```

The whole list, not the outputs that changed: a script applies it as it is, with no state of its own. `vdstatus.slots[].wallpaper` gives the same at any time, for a script that starts later. `null` means no wallpaper is declared: the script leaves that output alone (or applies its own default).

**The example script**, `contrib/wallpaper/vdm-wallpaper.sh`: reads `vdstatus` once, then follows `vdm.wallpapers` on socket2 and sets each output's wallpaper with `hyprctl hyprpaper wallpaper` (no `preload` since hyprpaper 0.8), skipping outputs whose wallpaper did not change. It needs `jq` and `socat`. It is an example, outside the plugin and its tests' guarantees; a script that rotates wallpapers (as the owner's `wallpaper-changer.sh`) must leave the outputs with a declared wallpaper alone, or the two fight.

### Interface additions

| Where | Addition |
|---|---|
| Configuration | `vdm.desktop(n, spec)`; the property fields as defaults in `vdm.desktops`. |
| `vdctl` | `desktop <n\|current> set <field>=<value>…`, `desktop <n\|current> reset [<field>…]`; JSON `op: "desktop"`. |
| Lua | `vdm.set_properties(n, spec)`, `vdm.reset_properties(n, fields)`. |
| `vdstatus` | `desktops[].properties` (the resolved fields that are set) and `desktops[].runtime` (the names of the fields set at runtime); `slots[].wallpaper`. The text form lists the properties after each desktop, runtime fields marked with `*`. |
| Events | `vdm.wallpapers` (`outputs[]`: `connector`, `output`, `desktop`, `wallpaper`); `vdm.desktops` with cause `properties` and the desktop, when its properties change. |
| Session | The runtime properties, by desktop, as runtime names. |
| Schemas | `vdctl`, `vdstatus`, `events`. |
| Repository | `contrib/wallpaper/` with the example script and its README. |

All additions within API version 1.

### What Hyprland 0.57 gives (spike)

Tried on 2026-12-05 (M10-02), in the test container with three kitty windows on workspace 1, and hyprpaper on the owner's machine:

- **Every field is honoured on a workspace that has windows**, shown or hidden: `layout` (dwindle to master and back, the windows re-laid in the new layout), `layout_opts` (master `orientation = "top"`), `gaps_in`, `gaps_out`, `border_size`. A hidden workspace gets the new layout when it is shown.
- **A rule alone changes nothing on screen**: Hyprland re-reads workspace rules when it lays a workspace out. `hl.workspace_rule` schedules a refresh after adding its rule (`REFRESH_MONITOR_STATES | REFRESH_WINDOW_STATES`); the plugin, after changing its rules, schedules `REFRESH_LAYOUTS | REFRESH_WINDOW_STATES` through the same refresher: layouts updated (`updateWorkspaceLayouts`), monitors recalculated, window data and decorations updated. Not the monitor states, which would reload the monitor rules.
- **The rule added last wins, field by field**: Hyprland merges every rule matching a workspace in their order. The plugin adds its rules after the configuration is read, so a desktop's fields win over the user's rules with selectors (`w[tv1]` for smart gaps); the fields a desktop does not set are left to them. A rule added later at runtime (`hyprctl eval 'hl.workspace_rule{…}'`) wins over the plugin's.
- **A runtime `hl.workspace_rule` on a single id of the reserved range is merged into the plugin's rule** (Hyprland's `replaceOrAdd` finds it by its workspace string), not added beside it; the plugin rewrites its fields at the next change of properties, slots or configuration, so such a change does not last. In the configuration the user's rule comes first and is already reported as a conflict.
- **hyprpaper 0.8.5**: `hyprctl hyprpaper wallpaper "<monitor>,<path>"` sets a wallpaper at once (a few milliseconds), with no `preload`; `preload`, `unload` and `listloaded` are no longer requests (`invalid hyprpaper request`), `listactive` lists what each monitor shows.

### Tests

- **Unit:** parsing and validation of the fields (types, ranges, unknown fields, `layout_opts` values, `~/` expansion); resolution (runtime, desktop, defaults, none; static slots); properties shifting on destroy; the wallpapers list for groups, static slots and outputs without a slot; which changes post `vdm.wallpapers` and which do not; the session round trip of runtime properties; `vdctl desktop` parsing.
- **Smoke:** a desktop with `master` and one with no gaps, read back from `hyprctl workspacerules -j` and from window geometry; switching and `vdm.wallpapers` on every output; `vdctl desktop set/reset` and a reload undoing it; destroy shifting properties; schemas of `vdstatus` and the events.

### Tasks

| Task | Content |
|---|---|
| M10-01 | Design: this section. |
| M10-02 | Spike: layouts, gaps, decorations and `layout_opts` changed live through the plugin's rules; merging with user rules with selectors; hyprpaper 0.8.5's requests. |
| M10-03 | Properties, the pure part: fields, validation, resolution, shifting on destroy, the wallpapers list; unit tests. |
| M10-04 | Applying: the plugin's workspace rules, re-layout, layout update; `vdm.desktop` and the defaults in the configuration; runtime `set` and `reset`, the session. |
| M10-05 | Wallpapers: `vdm.wallpapers`, `vdstatus.slots[].wallpaper`, the example script in `contrib/wallpaper/`. |
| M10-06 | Interface and documentation: `vdctl desktop`, Lua functions, `vdstatus`, events, schemas, `configuration.md`, `ipc.md`, this document; the smoke scenarios. |
| M10-07 | Release v0.9: changelog, a try on the owner's machine, version. |

After the release, as for v0.8: the Yoke Plugin (the properties in `desktops.status`, a command to set them) and yk-qshell (a layout picker in the options bubble).

## Scratchpads

*Planned for v0.10. Decided 2026-12-06 with the owner.*

Hyprland has special workspaces: a workspace shown above the current one on an output and hidden again with a key, the usual home of a drop-down terminal or a notes window. They are global: the terminal summoned on desktop 3 is the one summoned on desktop 1. With **scratchpads** each desktop has its own: the terminal of the `Code` desktop keeps its shell in the project, the one of the `Chat` desktop is another.

Decided with the owner:

- **One per desktop and name**, not one per output: a scratchpad is one special workspace, `special:vdm-<n>-<name>`, shown on the output with the focus. Rejected: one per desktop and slot (several open at once on different outputs; more state, for a case that needs many monitors).
- **Named**: the configuration declares one or more scratchpads by name (`term`, `notes`), each with its binding. Every desktop has each of them. Rejected: a single scratchpad per desktop (one binding, but a terminal and a notes window cannot both be at hand).
- **A switch closes it**: switching a group closes the scratchpad of the desktop it leaves that is open on one of its outputs; the new desktop's stays closed until it is summoned. Rejected: following the switch (opening the scratchpad of the same name on the new desktop), less predictable when a scratchpad is open only for a moment.
- **It launches its application when empty**: a scratchpad can declare a command; summoning a scratchpad with no window runs it there, as `vdctl exec` does, and shows it.

### Declaring scratchpads

```lua
vdm.scratchpad("term", { exec = "kitty --class vdm-term" })
vdm.scratchpad("notes", { exec = "obsidian" })
hl.bind("SUPER + grave", function() vdm.toggle_scratchpad("term") end)
hl.bind("SUPER + N", function() vdm.toggle_scratchpad("notes") end)
hl.bind("SUPER + SHIFT + grave", function() vdm.move_to_scratchpad("term") end)
```

| Field | Type | Meaning |
|---|---|---|
| `exec` | string | Optional. The command run through `/bin/sh -c` when the scratchpad is summoned with no window in it. |

A name is 1 to 32 characters among `a–z`, `0–9`, `_` and `-`, unique. `vdm.scratchpad` works only in the configuration, like the other declarations. How the windows look (floating, size, position) is left to the user's window rules, which can match the class the command sets or the workspace (`workspace = "special:vdm-"` prefix); the plugin only decides where they are.

### Which scratchpad, and where

`toggle` and `move` act on **the current desktop**: the active desktop of the focused output's group. On a static output, which has no desktop, they use the desktop of group `main`. The scratchpad opens on the focused output, as Hyprland's `togglespecialworkspace` does.

- **Toggle**: when the current desktop's scratchpad is open on the focused output, it closes. When it is open on another output, it moves to the focused one. Otherwise it opens; when it has no window and declares `exec`, the command is run with an exec rule that puts its window into the scratchpad, and the scratchpad opens at once (the window appears in it when it maps). Opening a scratchpad of the plugin on an output closes any other special workspace open there, as Hyprland does.
- **Move**: the focused window (or the one given) goes into the current desktop's scratchpad, which is then shown on the focused output with the window focused (v0.10 tried silently first: the window vanished into a closed scratchpad and looked lost); moved again with `move`, a window already in that scratchpad goes back to the current desktop on the focused output, focused, and the scratchpad closes when it is left empty (open and empty, it dims the desktop with nothing to focus). A floating window bigger than the output, or out of it, is fitted in it, centred, when it is moved in or out and when its scratchpad is shown: a terminal opening at its own size, bigger than a laptop panel, covered the whole output. A window in a scratchpad belongs to the desktop: `vdctl move` takes it out like any other window.
- **Switch**: when a group switches from desktop `d`, any scratchpad of `d` open on one of the group's outputs closes. Switching never opens one. Scratchpads of other desktops and the user's own special workspaces are left alone.

Native changes are followed: a user binding with `togglespecialworkspace vdm-3-term`, or Hyprland closing a special workspace, updates the state the plugin reports, as `sync_external` follows workspaces.

### Desktops created and destroyed

Scratchpads have no state of their own beyond their windows, so a created desktop has empty scratchpads. When desktop `k` is destroyed, the windows of its scratchpads go to the scratchpads of the same name of desktop `k − 1` (of `k + 1` when `k` is 1), as its other windows; the scratchpads of the following desktops are renumbered with them, their windows moved from `special:vdm-<n>-<name>` to `special:vdm-<n−1>-<name>`, and an open scratchpad stays open under its new name. **A window in a scratchpad makes its desktop occupied**: spare desktops do not shrink a desktop that has one, which would move it elsewhere.

### Sessions

A window in a scratchpad is saved as a place like the others, with the scratchpad's name: reopened after a restart, it goes back into the scratchpad of its desktop, closed. Scratchpads open at the restart are not opened again.

### Interface additions

| Where | Addition |
|---|---|
| Configuration | `vdm.scratchpad(name, spec)`. |
| `vdctl` | `scratchpad toggle <name>`, `scratchpad move <name> [window=<address>]`; JSON `op: "scratchpad"`, `action`, `name`, `window`. |
| Lua | `vdm.toggle_scratchpad(name)`, `vdm.move_to_scratchpad(name, address?)`. |
| `vdstatus` | `scratchpads` (the declared names, with `exec`); `desktops[].scratchpads` (`[{name, windows}]` for the scratchpads with windows); `slots[].scratchpad` (`{desktop, name}` open on the output, or `null`). |
| `vdwindows` | `desktops[].scratchpads[]` with their windows, `name` and `open` (the connector it is open on, or `null`). |
| Events | `vdm.scratchpad` (`desktop`, `name`, `connector`, `open`, `cause`: `toggle`, `move`, `switch`, `native`, `destroy`), whenever a scratchpad of the plugin opens, moves or closes. |
| Session | The scratchpad's name in a place. |
| Schemas | `vdctl`, `vdstatus`, `vdwindows`, `events`, the session file. |

All additions within API version 1. **What changes for existing users**: the plugin now opens and closes special workspaces, but only its own (`vdm-` names); [coexistence](#coexistence-with-the-user-configuration) says so. Without `vdm.scratchpad` nothing changes.

### What Hyprland 0.57 gives (spike)

Tried on 2026-12-06 (M11-02), in the test container with two outputs and hyprland-vdm 0.9 loaded, through Hyprland's own dispatchers (the plugin calls the same actions):

- **Toggling a special workspace that does not exist creates it, empty, and opens it** on the focused output (`createworkspace`, then `activespecial>>special:vdm-1-term,WAYLAND-1` and `activespecialv2`). Toggling it again closes it (`activespecial>>,WAYLAND-1`). Toggled from another output while open, it **moves**: closed on the first output, opened on the second, both reported.
- **An exec rule `workspace = "special:vdm-1-term silent"` puts the window into the special workspace**, open or closed. Toggled right after the launch, before the window maps, the special workspace opens empty and the window appears in it when it maps: summoning with `exec` can open at once.
- **A special workspace lives only while it is open or has windows**: one closed with no window is destroyed at once, and one whose last window is moved out is destroyed (`destroyworkspace`). So the plugin keeps no state for a scratchpad beyond its windows and where it is open.
- **Moving a window between two special workspaces** (`hl.dsp.window.move{ workspace = "special:…", follow = false }`) works, silently. Renaming a special workspace was not needed: renumbering moves the windows to the new name, and an open scratchpad is opened again under its new name on the same output. Opening a special workspace on an output where another one is open replaces it.
- **A switch by hyprland-vdm leaves a special workspace open** (today's behaviour, also in the smoke test); nothing in Hyprland closes it, so closing the left desktop's scratchpads is the plugin's own step, which posts `activespecial` like a native toggle.
- **A fullscreen window under an open special workspace** stays fullscreen; the special workspace is shown above it with the focus, and closing it gives the focus back to the fullscreen window.
- `vdwindows` today skips windows on special workspaces, and `hyprctl clients -j` gives them no numeric workspace id: the plugin finds a scratchpad's windows by the workspace name.

### Tests

- **Unit:** name validation and declaration; which desktop and output a toggle and a move act on (groups, static outputs); the switch closing only the left desktop's scratchpads; destroy (merge into `k − 1` or `k + 1`, renumbering, open state); emptiness with scratchpad windows; the session round trip of a place with a scratchpad; `vdctl scratchpad` parsing.
- **Smoke:** toggle with `exec` launching kitty into the scratchpad and showing it; toggle again closing it; the same name on another desktop empty; a switch closing it; move in and out; toggle from another output moving it; a native `togglespecialworkspace` reported; destroy renumbering; a reload keeping the windows; schemas of `vdstatus`, `vdwindows` and the events.

### Tasks

| Task | Content |
|---|---|
| M11-01 | Design: this section. |
| M11-02 | Spike: special workspaces from a plugin in Hyprland 0.57 (open, move, close on an output; exec rules into a special workspace; moving windows between specials; events). |
| M11-03 | Scratchpads, the pure part: declarations, names, targets of toggle and move, the switch, destroy and renumbering, emptiness, session places; unit tests. |
| M11-04 | Applying: special workspaces, toggle with exec, move, closing on switch, following native changes, destroy, sessions. |
| M11-05 | Interface and documentation: `vdctl scratchpad`, Lua functions, `vdstatus`, `vdwindows`, events, schemas, `configuration.md`, `ipc.md`, this document; the smoke scenarios. |
| M11-06 | Release v0.10: changelog, a try on the owner's machine, version. |

After the release, as before: the Yoke Plugin (scratchpads in `desktops.status`, a toggle command) and yk-qshell.

## Sticky windows

*Planned for v0.11. Decided 2026-12-06 with the owner.*

Some windows are wanted on every desktop: a music player, a video call, a chat kept at hand. Hyprland can **pin** a window, which then shows on every workspace of its output, but only a floating one, and pinning is lost on the next restart. A **sticky window** of hyprland-vdm follows its output from desktop to desktop, floating or tiled: when the output's group switches, the window is on the new desktop too.

Decided with the owner:

- **Made sticky by a key or by a rule**: a binding toggles the focused window (`vdm.toggle_sticky()`), and an application rule with `sticky = true` makes matching windows sticky when they open. Rejected: only one of the two (a key alone cannot cover an application opened every day; a rule alone cannot cover a window wanted for a while).
- **Floating and tiled**: a tiled window is sticky too, keeping its place in the layout of every desktop as far as the layout allows. Rejected: floating only, which Hyprland's pin already gives.
- **Moving it to a desktop unsticks it**: `vdctl move` (or a binding that moves windows to a desktop) means "put it there", so the window stays on that desktop as an ordinary window. Rejected: staying sticky and only changing the output it follows, which would make a move to a desktop do nothing visible.

### Declaring and toggling

```lua
hl.bind("SUPER + P", function() vdm.toggle_sticky() end)
vdm.app_rule({ match = { class = "^(Spotify|mpv)$" }, sticky = true })
```

- `vdm.toggle_sticky(address?)` toggles the focused window, or the one given; `vdctl sticky <on|off|toggle> [window=<address>]` does the same from a script.
- `sticky = true` in `vdm.app_rule` makes a matching window sticky when it opens. Such a rule has only `match` and `name`: the window opens where it would with no rule, on the current desktop of its output, and then follows that output. `desktop`, `follow`, `slot`, `output` and `group` are refused with it; a `monitor` in the user's own `hl.window_rule` chooses the output. The plugin installs it as a Hyprland window rule that adds the tag `vdm-sticky`, so the user's rules can style sticky windows.
- A window on a static output can be made sticky, but has nothing to follow: static outputs have no desktops. It follows again when it is on a managed output.
- A window in a scratchpad cannot be sticky (`not_applicable`); moving a sticky window into a scratchpad unsticks it.

### Following the switches

A sticky window belongs to **its output**, the one it is on: when the workspace shown on that output changes to another desktop of the plugin, the window goes with it. Outputs are independent: a sticky window on the laptop panel follows the panel's slot, not the other outputs of the group. Moved to another output (with the mouse, `movewindow mon:`), it follows that one.

- **Floating windows are pinned**: the plugin pins them with Hyprland's own pin, which moves them with the workspace at every change, with no animation and above the tiled windows. A sticky window made tiled is unpinned and followed by the plugin; made floating again, it is pinned again.
- **Tiled windows are moved by the plugin**: on a switch, before showing the new workspaces, the plugin moves each sticky tiled window of an output from the workspace it leaves to the one it shows, so the window is already in the new desktop when it appears. Native changes (`sync_external`) are followed after the fact, when Hyprland reports them.
- **Fullscreen** is kept: a sticky window fullscreen on one desktop is fullscreen on the next. A floating sticky window made fullscreen is unpinned (Hyprland does not pin a fullscreen window) and moved like a tiled one until it leaves fullscreen.
- Workspaces outside the plugin's desktops (a workspace the user opened by number beyond the reserved range, a special workspace) are not followed: the window stays on the last desktop it was on until the output shows a desktop again.

### What sticky does not change

- **A sticky window does not make a desktop occupied**: it is on every desktop, so spare desktops and `vdctl destroy` ignore it. Destroying the desktop it is on leaves it on the output's new current desktop.
- `vdwindows` lists it on the desktop where it is at the moment, with `sticky: true`; clients that draw previews can show it on every desktop.
- **Unsticking** leaves the window where it is: on the desktop shown at that moment.
- Closing the window ends it; reopening the application makes it sticky again only through a rule.

### Sessions

A sticky window is saved as a place with `sticky: true` and its display: reopened after a restart, it goes to the current desktop of that display and is sticky again. The window's own rule, if any, would make it sticky anyway. After a plugin reload the windows are the same: the session file keeps the addresses of the sticky windows, which are sticky again when the plugin loads (the plugin unpins them when it unloads).

### Interface additions

| Where | Addition |
|---|---|
| Configuration | `sticky` in `vdm.app_rule` (then with only `match` and `name`). |
| `vdctl` | `sticky <on\|off\|toggle> [window=<address>]`; JSON `op: "sticky"`, `action`, `window`. |
| Lua | `vdm.toggle_sticky(address?)`. |
| `vdwindows` | `sticky` on every window. |
| `vdstatus` | `sticky` (the addresses of the sticky windows, with their connector). |
| `vdrules` | `sticky` on every rule. |
| Events | `vdm.sticky` (`address`, `sticky`, `connector`, `cause`: `toggle`, `rule`, `move`, `scratchpad`, `session`, `closed`) when a window becomes sticky or stops being sticky. |
| Session | `sticky` in a place. |
| Schemas | `vdctl`, `vdstatus`, `vdwindows`, `vdrules`, `vdsession`, `events`. |

All additions within API version 1. **What changes for existing users**: nothing without `toggle_sticky` or a rule with `sticky`. The plugin pins and unpins only the windows it made sticky; a window the user pins with Hyprland's own `pin` is left alone, as it is today.

### What Hyprland 0.57 gives (spike)

Tried on 2026-12-06 (M12-02), in the test container with hyprland-vdm 0.10 loaded, through Hyprland's own dispatchers. From the sources of Hyprland 0.57.2: `pinWindow` refuses a window that is not floating or is fullscreen ("Window does not qualify to be pinned"), and `CMonitor::changeWorkspace`, when not internal, moves the pinned windows of the old workspace to the new one; the plugin's switch calls it with `internal = false`.

- **A pinned floating window follows `vdctl switch`**: after the switch it is on the new desktop's workspace, same position and size, and keeps the focus (Hyprland leaves a focused pinned window focused).
- **Making a pinned window tiled unpins it**, with only `changefloatingmode>>…,0` and no `pin` event: the plugin follows floating changes (it already listens to them) and moves to its own handling of a tiled sticky window; made floating again, the plugin pins it again.
- **A tiled window moved silently to the hidden workspace just before the switch** is already in the layout when the workspace shows (dwindle: it takes a split next to the window there; the window left behind takes its space). The focus goes to the new workspace's last focused window, as for any switch.
- **A fullscreen tiled window moved the same way stays fullscreen** on the new workspace, which it covers after the switch, focused.
- **Pinning a tiled or fullscreen window fails** with the warning above: the plugin never pins those.
- **A tag set by a window rule (`tag = "+vdm-sticky"`) is already on the window at `window.open_early`**, before the `window.open` the plugin listens to, shown as `vdm-sticky*` (a tag set by a rule). So a rule with `sticky = true` is installed as a Hyprland window rule setting that tag, the matching is Hyprland's, and the plugin reads the tag when the window opens.

### Tests

- **Unit:** which windows follow which output on a switch (groups, several outputs, static outputs, workspaces outside the desktops); unsticking on move and on scratchpad; emptiness ignoring sticky windows; rules with `sticky` (validation: no `desktop`, no `follow`); the session round trip of a sticky place; `vdctl sticky` parsing.
- **Smoke:** toggle on a floating kitty (pinned, follows a switch, unsticks); a tiled kitty following switches forth and back; two outputs, each following its own; a rule making a window sticky when it opens; `vdctl move` unsticking; a sticky window not keeping a spare desktop; a native workspace change followed; schemas of `vdstatus`, `vdwindows`, `vdrules` and the events.

### Tasks

| Task | Content |
|---|---|
| M12-01 | Design: this section. |
| M12-02 | Spike: pin, moving tiled and fullscreen windows across a switch, tags from window rules at map time, focus, in Hyprland 0.57. |
| M12-03 | Sticky windows, the pure part: the sticky set, who follows which output, unsticking, emptiness, rules, session places; unit tests. |
| M12-04 | Applying: pin and unpin, moving tiled windows on switches and native changes, floating changes, rules at map time, closing, sessions. |
| M12-05 | Interface and documentation: `vdctl sticky`, Lua, `vdstatus`, `vdwindows`, `vdrules`, events, schemas, `configuration.md`, `ipc.md`, this document; the smoke scenarios. |
| M12-06 | Release v0.11: changelog, a try on the owner's machine, version. |

After the release, as before: the Yoke Plugin (sticky windows in the windows list, a toggle command) and yk-qshell.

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

Declarations are dropped when Hyprland starts a reload (`config.preReload`) and rebuilt from the new parse, then selection runs again. After every reload the plugin also registers its Lua events again: Hyprland 0.57 recreates its Lua event handler on reload and would otherwise stop delivering them to `hl.on` handlers. Each group keeps its active desktop if it still exists, otherwise it moves to the last one. When the number of desktops decreases (a lower `count`, or a `max` below the current number), the workspaces of the removed desktops lose their persistence; their windows stay where they are, reachable with native commands, and a warning names them. A configuration with errors leaves the previous valid state in place.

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

Until v0.6 nothing was persisted across Hyprland restarts. From v0.7 the [session](#sessions) is written on unload and on exit and read back on load: after a plugin reload the desktops, names, groups and homes of windows are as they were; after a restart the desktops come back and reopened applications go back to their place. Applications without a place are placed when they open by [application rules](#application-rules).

## Coexistence with the user configuration

- Workspaces outside the reserved range, named workspaces and special workspaces are never created, moved, renamed or switched by the plugin, and switching never opens or closes a special workspace, with one exception from v0.10: the plugin's own [scratchpads](#scratchpads), special workspaces named `special:vdm-<n>-<name>`, which it opens, closes and fills, and which a switch closes when their desktop is left. The user's other special workspaces stay untouched.
- If a user workspace rule targets a single id in the reserved range, the plugin's rule wins and a warning names the user rule, once per reload. Rules with selectors (`r[1-10]`, `name:…`, `m[…]`) are not conflicts; note that Hyprland does not make workspaces persistent through range selectors.
- The plugin never changes or removes user workspace rules: it only adds and removes its own.
- Native workspace keybinds on managed workspaces keep working and are followed through [native workspace changes](#native-workspace-changes).
- Monitor rules: see [applying a profile](#applying-a-profile); kanshi cannot be used together with profiles.

- Window rules: the plugin's [application rules](#application-rules) come after the user's, so their `workspace` wins for the same window; every other effect of `hl.window_rule` is untouched. From v0.11 a rule with `sticky` adds only the tag `vdm-sticky`.
- Pinning (*from v0.11*): the plugin pins and unpins only the [sticky windows](#sticky-windows), and only while they are sticky; a window the user pins with Hyprland's `pin` is left alone, and it does not keep its desktop occupied, as before.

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
| **Home** | The display a window goes back to when it gets a slot again, remembered when the plugin merged the window away from it (v0.6). |
| **Lid output** | The output declared with `lid = true`, left out of selection while the lid is closed and other displays are connected (v0.6). |
| **Managed workspace** | A workspace whose id is in the reserved range. |
| **Match kind** | How the profile was selected: `exact`, `partial` or `fallback`. |
| **Place** | Where a window was at the last save (class, initial title, desktop, display), taken once by a window that opens after a restart (v0.7). |
| **Previous desktop** | A group's active desktop before the last change, the target of `switch("last")` (v0.6). |
| **Reserved range** | The workspace ids the plugin owns. |
| **Session** | The plugin's runtime state, written to `$XDG_STATE_HOME/hyprland-vdm/session.json` and read back on load (v0.7). |
| **Sequence number** (`seq`) | Counter of the events posted since the plugin was loaded, also reported by queries. |
| **Snapshot** | The result of a query, consistent with the event whose `seq` it reports. |
| **Transition** | A period in which the plugin's state is changing: hot-plug debounce, a selection being applied, a configuration reload. |
