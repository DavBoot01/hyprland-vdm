# hyprland-vdm

Virtual desktops for Hyprland. A desktop is a set of workspaces, one per monitor, that are shown together: switching to desktop 2 changes every monitor at once. The plugin also recognises the connected displays and applies a matching layout, so the monitor order, and with it the workspaces each monitor shows, stays stable when cables move. External applications such as shells and bars control it and follow its state through Hyprland's sockets.

> **Status: v0.11.** Desktops, switching, window operations (move, focus, swap), monitor profiles (replacing kanshi) with manual selection, groups and static monitors, the touchpad swipe, application rules (open an application on a desktop and output, launch with a target), dynamic desktops (create, destroy, spare), docking (windows back on their display, the laptop lid, back to the previous desktop), sessions (state kept across restarts, reopened applications back in their place), capturing a layout arranged by hand as a profile, desktop properties (layout, gaps, border, decorations and wallpaper per desktop), scratchpads per desktop, sticky windows (on every desktop of their output) and the client interface (`vdctl`, `vdstatus`, `vdwindows`, `vdprofile`, `vdrules`, `vdsession`, `vdm.*` events) work. See [CHANGELOG.md](CHANGELOG.md).

## Documentation

- [docs/design.md](docs/design.md): concepts, behaviour and design decisions.
- [docs/configuration.md](docs/configuration.md): Lua configuration reference.
- [docs/ipc.md](docs/ipc.md): commands, queries and events for external applications.
- [docs/schema/](docs/schema/): JSON schemas of the client interface.

## Requirements

- Hyprland **0.57.x**, with its development headers. The plugin uses Hyprland's internal C++ API: rebuild it after every Hyprland update, otherwise it refuses to load.
- A C++23 compiler (GCC 13+ or Clang 16+), CMake 3.19+, pkg-config, nlohmann/json.
- Optional: [just](https://github.com/casey/just) for the shortcuts below, GoogleTest for unit tests, `jq`, `socat` and `python3` for the smoke tests.

## Build and install

```sh
just build      # cmake -B build && cmake --build build
just install    # installs to ~/.config/hypr/plugins/libhyprland-vdm.so
```

Then load it from `hyprland.lua`, guarding the plugin section (see [configuration](docs/configuration.md#loading-the-plugin)):

```lua
hl.plugin.load(os.getenv("HOME") .. "/.config/hypr/plugins/libhyprland-vdm.so")

if hl.plugin.vdm then
    -- plugin configuration
end
```

or by hand with `just load` / `just reload` / `just unload`.

On Arch Linux, `pkg/arch/PKGBUILD` builds a package of a released version (`cd pkg/arch && makepkg -si`), which installs the plugin as `/usr/lib/hyprland-vdm/libhyprland-vdm.so`: load that path instead. Rebuild the package after every Hyprland update.

## Development

Continuous integration: build and unit tests on every push and pull request (`.github/workflows/ci.yml`); the smoke tests on a self-hosted runner (`smoke.yml`, see [dbg/runner](dbg/runner/README.md)).

| Command | Does |
|---|---|
| `just unit` | Unit tests of the pure logic (`src/core`), through CTest. |
| `just smoke [-r] [-w] [-p] [-k]` | End-to-end checks in a nested Hyprland with three outputs; never touches the running session. |
| `just smoke-all` | Unit tests and every smoke scenario. |
| `just smoke-container [-r] [-w] [-p]` | The same, in a podman container under a headless compositor: nothing on the screen. See [dbg/runner](dbg/runner/README.md). |
| `just tidy` | clang-tidy on all sources. |

Source layout:

| Folder | Contents |
|---|---|
| `src/core` | Pure logic: desktop model, workspace id scheme, profiles, rules, homes, sessions and places. Built without Hyprland headers, unit-tested. |
| `src/config` | Lua configuration: `vdm.*` functions and their validation. |
| `src/hypr` | `CHyprlandUtils`, the only code that touches Hyprland internals. |
| `src/manager` | Applies the model to Hyprland: workspaces, rules, switching. |
| `src/ipc` | hyprctl commands, queries and events. |
| `src/log` | Logging. |
| `tests/unit` | GoogleTest unit tests. |
| `dbg` | Nested test configuration, smoke test and helpers; `dbg/runner`: container and CI runner. |

## License

BSD 3-Clause, see [LICENSE](LICENSE); compatible with Hyprland's license.

## Acknowledgments

Inspired by [hyprland-virtual-desktops](https://github.com/levnikmyskin/hyprland-virtual-desktops), which provided valuable insights into Hyprland plugin development.
