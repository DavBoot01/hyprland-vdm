# Changelog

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
