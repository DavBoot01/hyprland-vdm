# Changelog

## v0.11.1 — 2026-12-07

Install with hyprpm.

- `hyprpm.toml`: `hyprpm add https://github.com/DavBoot01/hyprland-vdm`, `hyprpm enable hyprland-vdm`, and `hyprpm reload` at startup (`hl.on("hyprland.start", …)`). Builds for Hyprland 0.57.0 and later (`since_hyprland`).
- README: features, installation (hyprpm, Arch package, from source) and a quick start.
- `just hyprpm-container` installs the committed plugin with hyprpm in a container and checks it, including the load at startup.
- No change to the plugin's behaviour.

## v0.11.0 — 2026-12-07

Sticky windows: a window on every desktop of its output, floating or tiled, following its output's switches.

- `vdctl sticky <on|off|toggle> [window=…]` (`vdm.toggle_sticky(address?)`, JSON `op: "sticky"`) makes the focused window, or the one given, sticky or ordinary again. A floating window is pinned with Hyprland's pin; a tiled, maximized or fullscreen one is moved by the plugin to the new desktop before it shows, and keeps the focus when it had it. Made floating or tiled later, it changes from one way to the other.
- `sticky = true` in `vdm.app_rule` makes matching windows sticky when they open (and open ones with `apply_rules`); such a rule has only `match` and `name`, and tags the windows `vdm-sticky`.
- Moving a sticky window to a desktop (`vdctl move`) or into a scratchpad makes it ordinary again. A sticky window does not keep a desktop occupied for spare desktops. Sessions keep sticky windows across a plugin reload and a restart.
- `vdstatus.sticky`, `sticky` on every `vdwindows` window, `sticky` on `vdrules` rules (with `desktop` `null`), `sticky` in vdsession places; the `vdm.sticky` event (`cause` `toggle`, `rule`, `move`, `scratchpad`, `session` or `closed`).
- All additions within API version 1; schemas updated (`vdctl`, `vdstatus`, `vdwindows`, `vdrules`, `vdsession`, `events`).
- The command dispatcher now needs a branch for every `vdctl` command (a compile-time check), so a new command cannot fall through to `apply_rules`.

## v0.10.0 — 2026-12-06

Scratchpads: every desktop has its own drop-down terminal, notes or any window summoned with a key.

- `vdm.scratchpad(name, { exec })` declares a scratchpad every desktop has; each is the special workspace `special:vdm-<desktop>-<name>`. Names: 1 to 32 characters among `a–z`, `0–9`, `_`, `-`.
- `vdctl scratchpad toggle <name>` (`vdm.toggle_scratchpad`) acts on the current desktop's, on the focused output: opens it (running `exec` into it when it is empty), closes it, or brings it over from another output. `vdctl scratchpad move <name> [window=…]` (`vdm.move_to_scratchpad`) puts a window into it and shows it, or takes one already in it back to the current desktop, closing the scratchpad when it is left empty. A floating window bigger than the output, or out of it, is fitted in it. JSON `op: "scratchpad"`.
- A switch closes the left desktop's scratchpads on the group's outputs; the user's own special workspaces are left alone. Destroying a desktop merges its scratchpads into the previous desktop's and renumbers the following ones, an open one staying open. A window in a scratchpad keeps its desktop occupied, and a session puts it back into its scratchpad after a restart.
- `vdstatus.scratchpads`, `desktops[].scratchpads`, `slots[].scratchpad`; `vdwindows.desktops[].scratchpads`; `scratchpad` in vdsession places; the `vdm.scratchpad` event (`cause` `toggle`, `move`, `switch`, `destroy` or `native`).
- All additions within API version 1; schemas updated (`vdctl`, `vdstatus`, `vdwindows`, `vdsession`, `events`).

## v0.9.0 — 2026-12-05

Desktop properties: each desktop can have its own layout, gaps, border, decorations and wallpaper.

- The fields `layout`, `layout_opts`, `gaps_in`, `gaps_out`, `border_size`, `no_rounding`, `no_shadow`, `decorate` and `wallpaper` in `vdm.desktops` are the defaults of every desktop; `vdm.desktop(n, spec)` sets those of one desktop. They go into the plugin's workspace rules on every lane, so they apply on every output, also to workspaces not shown, and win over selector rules for the fields they set. Static outputs get the defaults only. A destroyed desktop's followers keep their own properties under their new number.
- At runtime, until the next reload: `vdctl desktop <n|current> set <field>=<value>…` and `reset [<field>…]` (JSON `op: "desktop"`), `vdm.set_properties` and `vdm.reset_properties`. The layout changes at once; the session keeps them.
- Wallpapers stay outside the plugin: `vdstatus.slots[].wallpaper` and the new `vdm.wallpapers` event (every output, whenever one changes) say which wallpaper each output should have, and `contrib/wallpaper/vdm-wallpaper.sh` is an example that applies it with hyprpaper.
- `vdstatus.desktops[].properties` and `runtime`; `vdm.desktops` with cause `properties`.
- All additions within API version 1; schemas updated (`vdctl`, `vdstatus`, `events`).

## v0.8.0 — 2026-12-04

Capturing a layout: arrange the displays of a desk with any tool and get the profile to paste.

- `vdctl layout edit` (`vdm.layout("edit")`) suspends the plugin's handling of the displays: no selection, `vdctl profile` refused, no `output_management_override` warning. Arrange the displays with wdisplays, wlr-randr or `hyprctl eval 'hl.monitor{…}'` (nwg-displays does not work with a Lua configuration). A configuration reload ends the editing, `vdctl layout cancel` puts the displays back to the profile, and connecting or disconnecting a display or the lid cancels it with a notice (`layout_edit_cancelled`).
- `hyprctl vdprofile capture <name>` (`vdm.capture(name)`) prints a `vdm.output(...)` line for every display no declaration recognises and the `vdm.profile(<name>, …)` block for the displays as they are: positions, the mode, scale, transform and vrr that differ from the declarations (always with scale `auto`), displays turned off and mirroring, slots from left to right. Re-capturing an existing profile keeps its groups, static outputs and `extra`. With the lid closed the panel is left out, and a re-captured profile keeps the panel's entry as it was. Warnings as comments: an earlier profile matching the same displays exactly, identical displays without serial, displays without EDID data. Pasting the text and reloading selects the profile with no modeset.
- `vdprofile.editing`, `editing` in the `vdm.profile` event (also posted when the editing starts or ends), the `layout_editing` notice.
- All additions within API version 1; schemas updated (`vdctl`, `events`) and a new `vdprofile` schema (state, `identify`, `capture`). The test image has wlr-randr.

## v0.7.1 — 2026-12-04

Two event fixes, an Arch Linux package and continuous integration.

- Fix: `vdm.session` is now posted also when the places waiting change (a place taken by a window, or the places forgotten with `vdctl session forget`), with `restored` null and the number still waiting, so a client showing `vdstatus.session.pending` knows to query again. In v0.7.0 it came only when a session was restored.
- Fix: `vdm.windows` names the workspace a moved window left, not only the one it went to. When Hyprland posts the move the window already has its new workspace, so the old one was refreshed only when another event touched it; the plugin now remembers the workspace of every window.
- Packaging: `pkg/arch/PKGBUILD` builds a release and installs the plugin as `/usr/lib/hyprland-vdm/libhyprland-vdm.so`, with the documentation. New CMake option `VDM_INSTALL_DIR` (default `~/.config/hypr/plugins`, as before).
- Build: new CMake option `VDM_BUILD_PLUGIN=OFF` builds only the pure core and its unit tests, without Hyprland's headers.
- Tests: build and unit tests on every push and pull request (GitHub Actions); the smoke tests can run in a podman container under a headless compositor (`just smoke-container`), locally or on a self-hosted runner. The smoke test is steadier where Hyprland is still busy.
- No interface changes: API version 1; the schemas change only in a description.

## v0.7.0 — 2026-12-03

Sessions: the plugin keeps its state across a plugin reload and a restart of Hyprland.

- Session file (`vdm.defaults{ persist = true }`, the default): `$XDG_STATE_HOME/hyprland-vdm/session.json`, JSON with a format version, written atomically a second after every change and when the plugin unloads or Hyprland exits, never before the first configuration without errors. A file of a Hyprland instance still running is neither read nor written (`session_ignored`); an unreadable one is renamed `session.json.bad`. `persist = false` leaves the file alone.
- What comes back: the number of desktops (within `min` and `max`), runtime names, the desktop each group shows and its previous desktop, a forced profile that still applies, the lid override; after a plugin reload also the homes of windows still away from their display. After a plugin reload the desktop the outputs show stays.
- Places: after a restart, every window that was open leaves a place. The next window opening with the same class and initial title (else the same class) goes to the same desktop on the same display, with its floating geometry and fullscreen mode; a display with no slot now sends it to group `main` with a home, so it goes back when the display returns. Native window rules put the window there as it maps; a burst of windows of the same class is sorted out right after. Each place is used once and waits until a window takes it, across further restarts. `vdctl exec` wins over places, places win over application rules.
- `vdctl session save|forget` and `vdm.session(action)`: write now, or drop the places still waiting. New `vdsession` query (file, when written, how the plugin started, the places with the workspace each would use now); `vdstatus.session`; `vdm.session` event (a session restored, or the places waiting changed); `session_restored` notice following `defaults.notify`.
- Fix: a nested Hyprland (no session of its own) no longer reads the host's lid.
- All additions within API version 1; schemas updated (`vdctl`, `vdstatus`, `events`) and a new `vdsession` schema.

## v0.6.0 — 2026-12-03

Docking: windows back on their display, the laptop lid, back to the previous desktop.

- Windows back on their display (`vdm.defaults{ restore = true }`, the default): when a display goes away, each window the plugin merges into another slot remembers it (its declaration, else make/model/serial when the serial is known, else its connector), and goes back to it when it gets a slot again, at any desk, on the desktop it is on then, with its floating position and size and its fullscreen mode. Moving the window to another display, or closing it, forgets it; another desktop of the same display does not. `vdwindows` reports each window's `home`; an info notice `windows_restored` follows `defaults.notify`. A display that only changes slot keeps its windows.
- Lid: `vdm.output{ lid = true }` marks the laptop panel (at most one). With the lid closed and another display connected, the panel leaves the connected set and every profile, profiles left empty are dropped, and selection runs on the rest, so existing profiles keep working; the panel is turned off and its windows come back when the lid opens. With the panel alone nothing changes. The plugin follows the lid switch devices itself and reads `/proc/acpi` at load; `vdctl lid closed|open|auto` and `vdm.lid()` override it. Reported as the `vdm.lid` event, the Lua event `vdm.lid.changed(closed)`, `vdstatus.lid` and `lid_closed` in `vdprofile`. A lid change drops a forced profile and waits for the debounce, like a hot-plug.
- Previous desktop: `vdm.switch("last")` and `vdctl switch last` go back to the desktop a group showed before; `vdm.desktops{ back_and_forth = true }` makes an explicit switch to the shown desktop do it, as in i3. It follows renumbering; `vdstatus` reports `previous` per group.
- Fix: a monitor rule change could stay pending until something redrew the screen (Hyprland applies monitor rules before the next frame); the plugin now requests a frame on every output, so a display turned on again by a profile or the lid comes back at once.
- All additions within API version 1; schemas updated (`vdctl`, `vdstatus`, `vdwindows`, `events`).

## v0.5.0 — 2026-12-02

Dynamic desktops: the number of desktops can change at runtime.

- `vdm.desktops{ min, max }` makes the number of desktops variable, between `min` (default 1) and `max` (default `stride − 1`); `count` keeps fixing it as before, and cannot be combined with them. A reload keeps the current number within the new bounds; loading the plugin with windows on desktops beyond `min` starts with enough desktops to include them.
- `vdm.create(name?)` and `vdctl create [name]` add a desktop at the end and answer with its number; `vdm.destroy(desktop?)` and `vdctl destroy [n|current]` remove one. The windows of a removed desktop go to the previous one, and the following desktops move down by one with their windows, names and fullscreen state; groups keep showing the same windows.
- `vdm.desktops{ dynamic = { spare, shrink_delay_ms } }` keeps `spare` empty desktops at the end, as in GNOME: using the last empty desktop adds one at once, and an extra empty desktop goes after the delay unless an output shows it. Requires `max`; `create` is refused, and so is a `destroy` that spare would undo.
- Application rules, `exec` and `vdm.workspace` accept desktops up to `max`; a rule aimed at a desktop that does not exist yet uses the last one until it does (`desktop_fallback` in `vdrules`).
- `vdstatus` reports `min`, `max` and `dynamic`; `vdm.desktops` events carry `count`, `cause` and `desktop`; `vdm.desktop` has the new cause `renumber`. A native change to a workspace beyond the current desktops is not followed and raises the warning `beyond_count`.
- `vdprofile` lists the declared profiles, each with `applicable` (every output it lists is connected), so a client can offer the profiles that can be forced.

## v0.4.0 — 2026-12-02

Application rules: open applications on a desktop and an output.

- `vdm.app_rule{ match, desktop, slot | output | group, follow, name }` turns into a native Hyprland window rule, so the window opens directly in its place. `match` takes the properties of `hl.window_rule`. Without a target the window opens on the focused output; `output` accepts declared outputs that follow their slot, resolved through the active profile; a missing target falls back to the first slot of group `main`.
- The rules are installed again after every reload and re-resolved when the profile, the slots or the focused output change; their workspace wins over `hl.window_rule`'s for the same window.
- `follow = true` switches the group to the rule's desktop when the window opens.
- `vdm.exec(command, opts)` and `vdctl exec` launch a command whose windows open on a desktop (Hyprland exec rules: they win over application rules).
- `vdm.apply_rules(address?)` and `vdctl apply_rules [window=…]` move windows already open to their rule's workspace.
- Removed the commands deprecated in v0.1: `vdlist`, `vdlayout`, `vdinfo`, `vdminfo` and `printmonitorinfo` (see "Removed commands" in `docs/ipc.md` for their replacements).
- `vdrules` and `vdm.rules()` list the rules with the workspace and output each one uses now; JSON schema `docs/schema/vdrules.schema.json`.

## v0.3.0 — 2026-12-02

- Manual profile selection: `vdctl profile <name|auto>` and `vdm.use_profile`. Only a profile whose outputs are all connected can be forced; the choice survives reloads while it still applies and is dropped when a display is connected or disconnected. Queries and events report `forced`.
- Swap of tiled windows: `vdctl swap window=… with=…` and `vdm.swap_windows`, on the same or different workspaces, without moving the cursor; floating, fullscreen and maximized windows answer `not_applicable`.
- Touchpad swipe between desktops (`vdm.desktops{ swipe = { fingers, distance, invert } }`): a horizontal swipe on a managed output switches its group to the next or previous desktop; vertical swipes and other finger counts are left to Hyprland.

## v0.2.0 — 2026-12-02

Monitor profiles: the plugin recognises the connected displays and applies a matching layout, replacing kanshi.

### Monitor profiles

- `vdm.output(name, spec)` declares a display by EDID fields (make, model, serial, compared exactly) or by connector, with mode, scale, transform, vrr and, optionally, its own workspace lane (`binding = "output"`).
- `vdm.profile(name, spec)` lists outputs with position, mode overrides, `disabled`, `mirror_of`, `group` and `static`, plus a policy for extra displays. Every declaration is checked when it is made; errors appear in Hyprland's error overlay.
- Selection: the first exact match, else the partial match with the most outputs, else a fallback that extends every display; deterministic. Extra displays are extended (right, left, above, below, without overlapping), mirrored or disabled; the plugin never turns every display off.
- The selection becomes Hyprland monitor rules that win over `hl.monitor` and disappear on unload. They are installed while the configuration is parsed, so a reload with the same selection causes no modeset; keep the plugin section after your `hl.monitor` rules.
- Hot-plug: a new display already gets its declared mode and scale on its first modeset; changes are debounced (`vdm.defaults{ debounce_ms }`, 500 ms) so a dock causes one profile change; commands sent meanwhile are queued.
- Slots follow the profile: groups switch on their own, static outputs keep desktop 1, outputs with their own lane keep their workspaces whatever their position. `vdm.workspace` accepts their names.
- `vdprofile` shows the displays, what they were recognised as and the plan; `vdprofile identify` prints ready-to-paste `vdm.output` lines.
- Events `vdm.profile` and Lua `vdm.profile.applied(profile, kind)`; `vdm.defaults{ notify }` notifies profile changes, naming unknown displays.
- A warning when an output-management client such as kanshi moves outputs away from the profile; a migration guide from kanshi in `docs/configuration.md`.

## v0.1.0 — 2026-12-01

First release of the redesign: virtual desktops and the client interface, for Hyprland 0.57.x.

### Desktops

- `vdm.desktops{ count, names, stride, max_slots, wrap, sync_external, name_template, notify }` in `hyprland.lua`, checked field by field; errors appear in Hyprland's error overlay and a configuration with errors keeps the previous settings.
- Desktop `d` on slot `L` is workspace `L × stride + d`; slots follow the natural order of connector names (`DP-2` before `DP-10`) and only the first `max_slots` are managed. Workspaces are named from `name_template`.
- Switching (`vdm.switch`, `vdctl switch`) changes every monitor at once, keeps focus and cursor where they are, and leaves fullscreen windows and open scratchpads alone; `next` / `prev` wrap around.
- Native workspace changes (keybinds, `hyprctl dispatch`, bars) on a managed workspace make the other monitors follow (`sync_external`).
- Window operations: move a window to a desktop on its own, a given slot or a given output, optionally following it; floating windows keep their relative position or go to `x`/`y`; focus a window on a hidden desktop.
- Runtime rename of desktops, until the next reload.
- Outputs appearing get their workspaces and show the current desktop; the windows of a disconnected output join the same desktop on the first remaining one.
- Existing workspaces and windows are adopted at load; a reload keeps the current desktop; lowering `count` releases the workspaces of the removed desktops, with a warning.
- User workspace rules on a single managed workspace are reported once per reload; the plugin's rule wins.

### Client interface (API 1)

- `vdctl switch|move|rename|profile|focus|swap`, in words or as one JSON object, with `ok` / `error` answers and the codes `bad_argument`, `not_found`, `not_applicable`, `not_ready`, `internal`. `profile` and `swap` answer `not_applicable` until v0.2 and v0.3.
- Queries `vdstatus` and `vdwindows [n]`, in text and JSON, with `api` and `seq`.
- Events on socket2: `vdm.ready`, `vdm.unloading`, `vdm.desktop`, `vdm.desktops`, `vdm.layout`, `vdm.windows` (debounced 50 ms) and `vdm.notice`, each with `v` and a `seq` consecutive with the queries'.
- Lua runtime functions with the same behaviour: `switch`, `move_window`, `focus_window`, `rename`, `use_profile`, `swap_windows`, `workspace`, `status`, `windows`; Lua event `vdm.desktop.changed(group, desktop)`.
- Commands that arrive while outputs are changing are queued (at most 32) and run afterwards.
- Notifications with a level and a stable code, shown by Hyprland and/or sent as `vdm.notice` (`vdm.defaults{ notify_via }`), the same one at most once every 10 seconds.
- JSON schemas of every answer and event in `docs/schema/`.

### Other

- Logging goes to Hyprland's log with the prefix `[vdm]`.
- The plugin waits for the first output when loaded from the configuration at startup, and sets up on the configuration reload Hyprland runs after loading a plugin.
- Deprecated, removed after v0.1: `vdlist`, `vdlayout`, `vdinfo`, `vdminfo`, `printmonitorinfo`.
- Development: unit tests (GoogleTest, `just unit`) and smoke tests in a nested Hyprland (`just smoke-all`).
