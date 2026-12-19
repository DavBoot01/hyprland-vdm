# Testing

How hyprland-vdm is tested, and how to try the plugin or a configuration without touching the Hyprland session you work in. The tests come in layers, from the fastest to the most complete:

| Layer | Command | What it runs | Needs |
|---|---|---|---|
| Unit tests | `just unit` | 214 GoogleTest tests of the pure logic, no Hyprland. List: [unit-tests.md](unit-tests.md). | A build. |
| Nested session | `source dbg/run_nested.sh` | A Hyprland in a window of your session, to try things by hand. | A Wayland session. |
| Smoke test | `just smoke [-r] [-w] [-p] [-k]` | Close to 500 end-to-end checks in a nested Hyprland with three outputs. | A Wayland session, kitty, `jq`, `socat`, `python3`. |
| All of it | `just smoke-all` | Unit tests and the five smoke scenarios. | As above. |
| Container | `just smoke-container [flags]` | Unit and smoke tests in a podman container under a headless compositor: nothing on the screen. | podman, a GPU (`/dev/dri`). |
| Next Hyprland | `just smoke-next [ref] [flags]` | The container tests with another Hyprland built from source, by default its development branch. | podman, a GPU, the network. |
| hyprpm | `just hyprpm-container` | Installs the committed plugin with hyprpm, as a user would. | podman, a GPU, the network. |
| CI | `.github/workflows` | Build and unit tests on every push; the smoke scenarios on a self-hosted runner. | See [dbg/runner](../dbg/runner/README.md). |

None of these commands changes the session you work in: everything that runs Hyprland runs a separate instance. `just load`, `just reload` and `just test` are the exception, on purpose: they load the plugin into the instance `HYPRLAND_INSTANCE_SIGNATURE` names, which is your session unless a nested one is exported (see below).

## Building

```sh
just build        # cmake -B build && cmake --build build: the plugin and the unit tests
```

The plugin is `build/libhyprland-vdm.so`, the unit test binary `build/vdm_unit_tests`. The plugin must be built against the Hyprland that will load it: a nested instance uses the same Hyprland as your session, so the same build works for both.

## Unit tests

```sh
just unit                                         # build, then run every test through CTest
ctest --test-dir build -R 'Selection\.'           # one suite
./build/vdm_unit_tests --gtest_filter='Session.*' # straight through GoogleTest
```

They cover `src/core` and the Lua readers: workspace ids, the desktop model, profiles and display recognition, capture, rules, `vdctl` parsing, sessions, scratchpads, sticky windows, swipe. Code that touches Hyprland (`src/hypr`, `src/manager`, `src/ipc`) is covered by the smoke test instead. Every test, with what it checks: [unit-tests.md](unit-tests.md). The monitor fixtures in `tests/fixtures` are described in [their README](../tests/fixtures/README.md).

## A nested Hyprland session

`dbg/run_nested.sh` starts a second Hyprland inside a window of your session, with its own outputs, configuration and sockets. It is the place to try the plugin by hand: a crash, a bad configuration or an unloaded plugin there leaves your session alone.

```sh
just build
source dbg/run_nested.sh -p        # three outputs, the plugin loaded by the configuration
hyprctl vdstatus                   # talks to the nested instance
source dbg/run_nested.sh -d        # closes it
```

The script must be **sourced** (bash or zsh), because it exports `HYPRLAND_INSTANCE_SIGNATURE` into your shell: from then on, every `hyprctl` in that terminal talks to the nested instance, and `just load`, `just reload` and `just test` load the plugin there. Other terminals still talk to your session. Close the nested instance with `-d`, or open a new terminal, to get back.

### Options

| Option | Does |
|---|---|
| `-m <n>` | Number of outputs, default 3: the first one comes with the instance, the others are created with `hyprctl output create wayland`. |
| `-p` | Load `build/libhyprland-vdm.so` from the configuration (`hl.plugin.load`), as a user would. Without it, load it by hand with `just load` or `hyprctl plugin load`. |
| `-r` | Add user workspace rules that overlap the plugin's (`VDM_TEST_RULES`): the plugin must leave them alone and report the conflicts. |
| `-w` | Open kitty windows on the plugin's workspaces at startup (`VDM_TEST_WINDOWS`). |
| `-d` | Close the instance started from this shell. |
| `-D` | Close every nested instance. |
| `-l` | List the nested instances. |
| `-h` | Help. |

### The test configuration

The nested instance reads `dbg/hyprland_test.lua`, not your `hyprland.lua`:

- three outputs `WAYLAND-1`, `WAYLAND-2`, `WAYLAND-3` with different sizes and scales (`1920x1080`, `1280x720`, `1920x1080` at scale 1.5), side by side;
- no animations and no automatic reload, so that state can be read right after a command;
- keybinds on **ALT**, because your session takes SUPER before the nested instance sees it: `ALT + Return` kitty, `ALT + Q` close, `ALT + F` fullscreen, `ALT + V` floating, `ALT + R` reload, `ALT + 1…5` Hyprland's own workspaces 1–5, `ALT + S` a special workspace of the user, `ALT + I` and `ALT + L` show `vdprofile` and `vdstatus` as notifications, `ALT + P` and `ALT + SHIFT + P` load and unload the plugin (with `-p`);
- the plugin section declares nothing by itself: it runs the file named by `VDM_TEST_EXTRA`, if any.

### Trying a configuration

Put the plugin declarations you want to try in a file, starting with `local vdm = ...`, and name it in `VDM_TEST_EXTRA` before starting the instance. The configuration runs it inside its guarded plugin section, at every reload:

```lua
-- /tmp/vdm-try.lua
local vdm = ...
vdm.desktops({ count = 4, names = { "Main", "Web", "Code", "Chat" } })
vdm.output("left",   { connector = "WAYLAND-1" })
vdm.output("right",  { connector = "WAYLAND-2" })
vdm.output("bottom", { connector = "WAYLAND-3" })
vdm.profile("desk", { outputs = {
    { output = "left",   position = "0x0" },
    { output = "right",  position = "1920x0", group = "side" },
    { output = "bottom", position = "0x1080", static = true },
} })
vdm.scratchpad("term", { exec = "kitty --class vdm-term" })
for i = 1, 4 do
    hl.bind("ALT + CTRL + " .. i, function() vdm.switch(i) end)
end
hl.bind("ALT + grave", function() vdm.toggle_scratchpad("term") end)
```

```sh
export VDM_TEST_EXTRA=/tmp/vdm-try.lua
export XDG_STATE_HOME=$(mktemp -d)      # a session file of its own
source dbg/run_nested.sh -p
hyprctl configerrors                    # empty when the declarations are valid
hyprctl vdstatus
```

Edit the file and run `hyprctl reload` (or `ALT + R`) to apply it again. Things to know:

- **Outputs have no EDID data** that tells them apart: every `WAYLAND-n` reports the same make and model. Declare them with `connector`.
- **Use your own state directory.** The plugin keeps its [session](configuration.md#sessions) in `$XDG_STATE_HOME/hyprland-vdm/session.json`. The plugin in the nested instance leaves alone a file written by your running session (it reports `session_ignored`), but with a directory of its own it can save and restore its own session, and your session's file is never in question.
- **No lid.** A nested instance does not read the lid switch: try the lid with `hyprctl vdctl lid closed|open|auto`.
- **Hot-plug** is `hyprctl output create wayland` and `hyprctl output remove WAYLAND-n`.
- **Swipe** is not covered by the smoke test (its recogniser is unit-tested), and touchpad gestures may not reach the nested window: try it in your session.

### Loading and reloading the plugin

Without `-p`, the instance starts without the plugin; load it when you want:

```sh
source dbg/run_nested.sh
just load          # build and load into the nested instance
just reload        # rebuild, unload and load again: the way to try a code change
just test          # reload, then print vdstatus and vdwindows
just unload
```

### Logs

- The plugin's lines in Hyprland's log carry `[vdm]`: `tail -f "$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/hyprland.log" | grep -F '[vdm]'`.
- What the nested Hyprland printed at startup is in `dbg/hyprland_nested.log`.
- The plugin's events: `socat -U - "UNIX-CONNECT:$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket2.sock" | grep '^vdm\.'`.

## The smoke test

`dbg/smoke_test.sh` (or `just smoke`) starts its own nested instance with `dbg/hyprland_test.lua` and three outputs, loads the plugin and checks it from the outside, through `hyprctl`, Hyprland's sockets and the log, as a shell or a user would. It changes the declarations through `VDM_TEST_EXTRA` and reloads between sections. Every answer, query and event is validated against the [JSON schemas](schema/). The exit code is the number of failures.

```sh
just smoke           # one scenario
just smoke -w -k     # with windows, and keep the instance afterwards to look around
just smoke-all       # unit tests and the five scenarios: plain, -r, -w, -r -w, -p
```

| Flag | Scenario |
|---|---|
| none | The plugin loaded with `hyprctl plugin load`, no windows at start, no user rules. |
| `-r` | User workspace rules that overlap the plugin's. |
| `-w` | kitty windows on managed workspaces at start. |
| `-p` | The plugin loaded by the configuration. |
| `-k` | Keep the nested instance running at the end. |

It runs from a copy of itself, so editing it during a run is safe, and it uses a state directory of its own. A run takes a few minutes; it needs kitty, `jq`, `socat` and `python3`.

### What it checks

Each section prints `== <name>` and one `PASS` or `FAIL` line per check.

| Section | Checks |
|---|---|
| load | The plugin loads, installs one workspace rule per desktop and slot, adopts the desktop already shown; the managed workspaces exist on the right outputs and are persistent; user rules are left intact and overlapping ones reported once; the user's special workspace is untouched. |
| hyprctl commands, vdctl | Word and JSON forms, answers valid against the schema with `seq`, every error code, failed commands changing nothing, `rename` on every lane. |
| queries | `vdstatus` and `vdwindows` against the schemas: count, slots in connector order, lanes, logical geometry at scale 1.5, reserved range, window geometry matching `hyprctl clients`; the same from Lua. |
| events | One `vdm.desktop` per change, consecutive `seq`, the first event after the snapshot, the Lua event `vdm.desktop.changed`. |
| lua configuration | A new number of desktops applied, removed desktops reported and destroyed, errors in the overlay naming the field, the previous state kept on errors, configuration and runtime functions refused in the wrong phase, `vdm.workspace`. |
| variable number of desktops | `min` and `max`, the number kept on reload and clamped, invalid combinations reported. |
| switching | Every output changes, focus and cursor stay, `output=`, `next`/`prev` wrapping, `last`, `back_and_forth`, fullscreen kept, the user's special workspace kept open. |
| native workspace changes | A workspace shown by Hyprland's own commands moves the group; `sync_external = false` does not. |
| window operations | `move` by address, to an output or slot, with `follow`, floating with `x`/`y` and across outputs; `focus_window`; `swap` across and within workspaces, refused for maximised and floating windows. |
| application rules | `vdrules` against the schema, slot, output, group and focused-output rules, `follow`, `apply_rules`, `exec` winning over rules, errors, rules kept across a reload with errors. |
| create and destroy | `create` and `destroy` with every lane, names, rules and windows following the renumbering, fullscreen kept, limits at `min` and `max`. |
| spare desktops | `dynamic`: growing when the last empty desktop is used, shrinking after the delay, never a shown desktop, refusals. |
| notifications | `notify_via` with `events`, `both`, and an invalid value. |
| config reload | Active desktop kept, runtime names dropped, the plugin still alive. |
| desktop properties | Properties in the workspace rules on every lane, layouts applied, `~` expanded, `vdctl desktop set`/`reset` and the Lua functions, errors, a reload dropping runtime values. |
| scratchpads | Toggle running the command, closing, moving between outputs, closed by a switch, per desktop, `move_to_scratchpad` in and out, oversized windows fitted, errors. |
| sticky windows | Rules, `vdctl sticky`, pinned floating windows, moved tiled and fullscreen ones following switches and native changes, focus kept, `move` and scratchpads ending stickiness, queries and events. |
| monitor hot-plug | A new output gets its lane and shows the group's desktop; commands during the transition are queued; a removed output's windows merge into slot 0. |
| windows back on their display | Tiled, floating and fullscreen windows merged away and back on the desktop they are on, geometry and fullscreen restored, homes forgotten when moved by hand, `restore = false`. |
| lid | `vdctl lid` with and without a lid output, the panel off and its windows merged, back on open, the debounce, `auto`, the Lua event. |
| monitor profiles | Disabled outputs, modes, scales and auto positions, groups and static output-bound slots, forced profiles, bursts of hot-plug, `identify` and `capture` round trips, the layout editing mode, unload restoring `hl.monitor` settings. |
| session file | Written under `XDG_STATE_HOME`, naming this instance, holding desktops, groups and a place per window. |
| unload | Commands, rules and the library released; the compositor alive with windows opening afterwards. |
| load/unload cycles | Three load and unload cycles. |
| removing a middle output | Slots and lanes shift, workspaces follow their display, switching still moves every slot. |
| sessions | A plugin reload and a restart of Hyprland bring back desktops, names and groups; reopened windows go back to their desktop, display, scratchpad and stickiness; `vdsession`, `session save`/`forget`, `persist = false`. |

## In a container

`just smoke-container` runs the unit tests and the smoke test in a podman container, with a headless mutter as the parent compositor: no window appears, no seat is needed, and the container sees only the checkout (read-only), `build/smoke` and `/dev/dri`. It takes the same flags as `just smoke`. Logs go to `build/smoke`. `just smoke-next` does the same with another Hyprland, built from source, to see what the next release will break. `just hyprpm-container` installs the committed plugin with hyprpm in the same image and checks that `hyprpm reload` loads it at startup. Both are described in [dbg/runner/README.md](../dbg/runner/README.md), with the CI workflows and the self-hosted runner.

## Adding a test

- **Logic** that needs no Hyprland belongs in `src/core`, with a unit test in the file of its area under `tests/unit`. Add a new file to the `vdm_unit_tests` sources in `CMakeLists.txt`.
- **Behaviour in Hyprland** gets a check in the matching section of `dbg/smoke_test.sh`, with `check "<description>" <command>`. Change the declarations with `extra_config '<lua>'` and `reload_config`, and restore what the next sections expect.
- **A new answer, query or event** gets its schema in `docs/schema` and a `schema_ok` check.
- Update [unit-tests.md](unit-tests.md) when adding or renaming unit tests.
