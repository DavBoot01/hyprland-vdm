# hyprland-vdm

Virtual desktops for Hyprland. A desktop is a set of workspaces, one per monitor, that are shown together: switching to desktop 2 changes every monitor at once. The plugin also recognises the connected displays and applies a matching layout, so the monitor order, and with it the workspaces each monitor shows, stays stable when cables move. External applications such as shells and bars control it and follow its state through Hyprland's sockets.

> **Status: v0.11.1.** Every feature below works with Hyprland 0.57. See [CHANGELOG.md](CHANGELOG.md).

![Two monitors switching desktop together](docs/demo/switch.gif)

## Features

- **Desktops across monitors.** A desktop is one workspace per monitor; switching changes every monitor at once. Fixed or dynamic number of desktops (GNOME-like spare desktops), names, back-and-forth, touchpad swipe.
- **Monitor profiles** (replaces kanshi). Displays recognised by make, model and serial; a profile per desk applied on hot-plug, with a stable monitor order; laptop lid support; profiles forced by hand or captured from a layout arranged with the mouse.
- **Groups and static monitors.** Monitors that switch on their own, or never switch.
- **Windows.** Move, focus and swap across desktops and monitors; windows go back to their display when it reconnects.
- **Application rules.** Open an application on a desktop and monitor, or launch it there from a keybind.
- **Sessions.** Desktops and window places kept across restarts; reopened applications go back where they were.
- **Per-desktop properties.** Layout, gaps, border, decorations and wallpaper for each desktop.
- **Scratchpads** per desktop (drop-down terminal, notes) and **sticky windows** that stay on every desktop of their monitor.
- **For shells and bars.** `hyprctl` commands and JSON queries (`vdctl`, `vdstatus`, `vdwindows`, `vdprofile`, `vdrules`, `vdsession`) and `vdm.*` events on Hyprland's sockets, with JSON schemas.

## Demos

The shell in these recordings is [yk-qshell](https://github.com/DavBoot01/yk-qshell); hyprland-vdm works with any bar or shell through `hyprctl` and its events. Two monitors are shown side by side.

**A window moves to desktop 3**, on the same monitor, and the view follows it:

![A window moved to another desktop](docs/demo/move-window.gif)

**The overview and the window switcher** of yk-qshell, built on the plugin's queries:

![The overview of the desktops and the window switcher](docs/demo/overview.gif)

**Closing the laptop's lid** takes its panel out of the layout: its windows come over to the monitors, and go back when the lid opens.

![Closing and opening the laptop's lid](docs/demo/lid.gif)

How they are recorded, with a configuration that keeps anything personal off the screen, is in [dbg/demo](dbg/demo/README.md).

## Compared with similar plugins

- [hyprland-virtual-desktops](https://github.com/levnikmyskin/hyprland-virtual-desktops) has the same core idea: a desktop spans every monitor and they switch together. It offers named desktops, rules that send an application to a desktop, a chosen monitor order, and layouts remembered across monitor changes. hyprland-vdm adds monitor profiles (displays recognised by make, model and serial, laptop lid), monitor groups and static monitors, sessions kept across restarts, per-desktop properties, scratchpads, sticky windows, and JSON queries with schemas for shells and bars.
- [split-monitor-workspaces](https://github.com/zjeffer/split-monitor-workspaces), now a Lua package, takes the opposite approach, like awesome and dwm: each monitor has its own numbered workspaces, and switching changes only the focused monitor. Choose it if you want monitors that move independently.

## Documentation

- [docs/guide.md](docs/guide.md): user guide, every feature with Lua examples and a complete configuration.
- [docs/configuration.md](docs/configuration.md): Lua configuration reference.
- [docs/testing.md](docs/testing.md): unit tests, a nested Hyprland to try things safely, the smoke test, containers and CI; [docs/unit-tests.md](docs/unit-tests.md) lists every unit test.
- [docs/ipc.md](docs/ipc.md): commands, queries and events for external applications.
- [docs/design.md](docs/design.md): concepts, behaviour and design decisions.
- [docs/schema/](docs/schema/): JSON schemas of the client interface.

## Requirements

- Hyprland **0.57.x** (Lua configuration). The plugin uses Hyprland's internal C++ API: it must be rebuilt after every Hyprland update, otherwise it refuses to load (hyprpm does this with `hyprpm update`).
- To build: a C++23 compiler (GCC 13+ or Clang 16+), CMake 3.19+, pkg-config, nlohmann/json, Lua 5.5.
- Optional: [just](https://github.com/casey/just) for the shortcuts below, GoogleTest for unit tests, `jq`, `socat` and `python3` for the smoke tests.

## Install

### With hyprpm

```sh
hyprpm update
hyprpm add https://github.com/DavBoot01/hyprland-vdm
hyprpm enable hyprland-vdm
```

Then load the enabled plugins at startup and allow hyprpm to load them, in `hyprland.lua`:

```lua
hl.permission("/usr/(bin|local/bin)/hyprpm", "plugin", "allow") -- if plugin permissions are enforced
hl.on("hyprland.start", function() hl.exec_cmd("hyprpm reload") end)
```

After a Hyprland update, run `hyprpm update` again.

### Arch Linux package

`pkg/arch/PKGBUILD` builds a package of a released version (`cd pkg/arch && makepkg -si`), which installs the plugin as `/usr/lib/hyprland-vdm/libhyprland-vdm.so`. Rebuild the package after every Hyprland update.

### From source

```sh
just build      # cmake -B build && cmake --build build
just install    # installs to ~/.config/hypr/plugins/libhyprland-vdm.so
```

or by hand with `just load` / `just reload` / `just unload`.

## Quick start

Load the plugin (unless hyprpm loads it) and put its configuration in a guarded section of `hyprland.lua`: Hyprland reads the configuration once before the plugin exists and again right after loading it (see [Loading the plugin](docs/configuration.md#loading-the-plugin)).

```lua
hl.plugin.load(os.getenv("HOME") .. "/.config/hypr/plugins/libhyprland-vdm.so") -- not with hyprpm

if hl.plugin.vdm then
    local vdm = hl.plugin.vdm
    vdm.desktops({ count = 5, names = { "Main", "Web", "Code", "Chat", "Media" } })

    for i = 1, 5 do
        hl.bind("SUPER + " .. i,         function() vdm.switch(i) end)
        hl.bind("SUPER + SHIFT + " .. i, function() vdm.move_window(i, { follow = true }) end)
    end
    hl.bind("SUPER + CTRL + right", function() vdm.switch("next") end)
    hl.bind("SUPER + CTRL + left",  function() vdm.switch("prev") end)

    -- Thunderbird always opens on desktop 4.
    vdm.app_rule({ match = { class = "thunderbird" }, desktop = 4 })
end
```

`hyprctl vdstatus` shows the desktops and monitors; `hyprctl vdprofile identify` prints a `vdm.output(...)` line for each connected display, to start a [monitor profile](docs/configuration.md#monitor-profiles).

## Development

How to test, and how to try the plugin in a nested Hyprland: [docs/testing.md](docs/testing.md). Continuous integration: build and unit tests on every push and pull request (`.github/workflows/ci.yml`); the smoke tests on a self-hosted runner (`smoke.yml`, see [dbg/runner](dbg/runner/README.md)).

| Command | Does |
|---|---|
| `just unit` | Unit tests of the pure logic (`src/core`), through CTest. |
| `just smoke [-r] [-w] [-p] [-k]` | End-to-end checks in a nested Hyprland with three outputs; never touches the running session. |
| `just smoke-all` | Unit tests and every smoke scenario. |
| `just smoke-container [-r] [-w] [-p]` | The same, in a podman container under a headless compositor: nothing on the screen. See [dbg/runner](dbg/runner/README.md). |
| `just hyprpm-container` | Installs the committed plugin with hyprpm in a container, as a user would (needs the network). |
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

## AI usage

The idea of hyprland-vdm is entirely mine. The plugin was born together with the idea of yk-qshell, with a shared goal: an experience on Hyprland similar to GNOME and KDE in how desktops are handled across several monitors. The architecture and structure of the plugin come from concrete needs of my daily work as a developer. The more advanced features emerged while developing yk-qshell, a multi-purpose bar built on Yoke and Quickshell.

The code was written almost entirely by AI (Claude Code, run locally). My direct work on the code was minimal and mostly concerned the structure of the project. Every feature follows the same path. First I design it. Then I describe it in a technical specification, which I hand to the AI for development and testing. The specifications belong to a project archive (a ledger) that I keep outside this repository. In that archive I also define the acceptance criteria of the tests. The test environment with a nested Hyprland was also started by me, then developed with the help of AI.

I have not read the code line by line. To verify it I rely on the automated tests (unit tests and smoke tests in a nested Hyprland) and on the checks I do by hand in daily use. My knowledge of the code is general, not detailed. All architectural choices, on the other hand, went through my supervision.

The documentation also derives from the ledger and the technical specifications, but its text was written entirely by AI.

Pull requests are opened from my account and carry "Generated with Claude Code". Commits carry only my `Signed-off-by`, even when the code was generated by AI: I sign them, as the person responsible for the project.

## Related projects

By the same author, and grown together with hyprland-vdm:

- [yk-qshell](https://github.com/DavBoot01/yk-qshell): a shell for Hyprland built on Quickshell and Yoke, with the desktop overview, window switcher and monitor options seen in the demos.
- [Yoke](https://github.com/yoke-project/yoke): the framework that connects yk-qshell to system services through plugins.
- [yoke-plugin-hyprland-vdm](https://github.com/DavBoot01/yoke-plugin-hyprland-vdm): the Yoke plugin that turns hyprland-vdm's state and commands into a Yoke service.

hyprland-vdm does not depend on any of them: any bar or shell can drive it through `hyprctl` and its events.

## License

BSD 3-Clause, see [LICENSE](LICENSE); compatible with Hyprland's license.

## Acknowledgments

Inspired by [hyprland-virtual-desktops](https://github.com/levnikmyskin/hyprland-virtual-desktops), which provided valuable insights into Hyprland plugin development.
