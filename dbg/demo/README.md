# Recording the demos

The demos in the README are recorded on a real session with yk-qshell as the shell. This folder holds what makes them repeatable and keeps anything personal off the screen.

| File | What it is |
|---|---|
| `vdm-demo.lua` | The vdm configuration of the recordings: outputs matched by connector, neutral profile names (`desk`, `single`, `laptop`), five desktops with a wallpaper each, the scratchpad and the keys. |
| `fill.sh open\|close` | Opens the filler windows of the scenes on their desktops and monitors (kitty, Chromium with empty profiles of its own), or closes them. |
| `config.sh on\|off\|status` | Puts `vdm-demo.lua` in place of `~/.config/hypr/conf/vdm.lua` (kept as `vdm.lua.pre-demo`) and reloads Hyprland; `off` puts yours back. |
| `wallpapers.sh [WxH]` | Makes one plain gradient per desktop in `~/.local/share/vdm-demo/wallpapers/`. |
| `record.sh <scene> [--only]` | Records a scene: each monitor with wf-recorder while the scene's actions run through `hyprctl vdctl` and `qs ipc` (keys pressed with wtype reach the focused window, not Hyprland's binds), then both monitors side by side in `build/demo/scene-<n>/scene-<n>.mp4`. Refuses unless the demo's configuration is on, and asks before starting. |
| `make.sh <clip.mp4> [width]` | Makes the WebM and the GIF of a clip (gifski, 1280 wide, 15 fps) and says whether one is over GitHub's 10 MB. |

## Before recording

1. Edit the connectors in `vdm-demo.lua` to your monitors (`hyprctl monitors`; a docking station may give them other names each time it reconnects), set `VDM_DEMO_LEFT` and `VDM_DEMO_RIGHT` to the same ones for the scripts, then `dbg/demo/config.sh on` and check `hyprctl configerrors` and `hyprctl vdstatus`.
2. Clean the screen:
   - do not disturb on, but only once the profile scenes are done: profile and lid notices are part of them;
   - no mail, chat, documents or tray icons that tell who you are or where you work;
   - filler windows with harmless content: source files of this repository, a browser on a public page; no `btop`, `ls -l`, `git log` with authors or a shell prompt that shows the user or the machine (`fill.sh` and the demo's scratchpad use `PS1='$ '`);
   - never show `vdprofile identify`, `vdprofile capture` or *Copy profile*: they print make, model and serial of the monitors.
3. Open the filler windows: `dbg/demo/fill.sh open`. Move your own windows off the desktops (a special workspace nobody shows), and empty the scratchpads.

## Scenes

Each scene is one clip of 8–15 seconds, recorded on the monitors it needs. "You" marks what only a person can do.

| # | Scene | Monitors | Actions |
|---|---|---|---|
| 1 | **Every monitor switches together** (the README's first clip) | both | `SUPER+1` … `SUPER+5`, then `SUPER+grave` back to the previous one; the wallpapers crossfade and the bar's indicator follows. |
| 2 | **A window moves to a desktop** | both | On desktop 1 a terminal; `SUPER+SHIFT+3`: it goes to desktop 3, on the same monitor, and the view follows. |
| 3 | **The overview and the window switcher** | both | `desktops overview` opens every desktop as miniatures; pick one. Then ALT+TAB (`desktops windows next`) across the windows of both monitors. |
| 4 | **A look for each desktop** | one | Desktop 3 is `master`, desktop 5 `monocle`; switch between them. Then right click on a desktop's square, choose `scrolling` in its options, and back. |
| 5 | **A scratchpad per desktop** | one | `SUPER+S` on desktop 1: a terminal drops in, type `echo desktop 1`. `SUPER+2`, `SUPER+S`: a different, empty terminal. `SUPER+1`, `SUPER+S`: the first one again. |
| 6 | **A sticky window** | one | A small floating clock or player; `SUPER+P`, then `SUPER+1` … `SUPER+3`: it stays on every desktop. |
| 7 | **Docking: monitor profiles** | both + laptop | You unplug the right monitor: profile `single`, its windows move to the other monitors. You plug it back: profile `desk`, the windows go back where they were. |
| 8 | **The laptop's lid** | both | Lid open, a terminal on the laptop's panel. You close the lid at one tone: the panel leaves the layout and the terminal comes over to the monitors; you open it at two tones: it goes back. |
| 9 | **Sessions** (optional) | both | After a restart of Hyprland the desktops and the windows come back to their places. Needs a restart: recorded last, or in a nested Hyprland. |

Scenes 1, 2, 3 and 8 are the ones the README needs; the others can go in the user guide. Scene 7 needs monitors that can be unplugged one at a time: behind a docking station that drops both when one goes, the laptop is left alone, with its lid closed it locks, and the dock may give the monitors other connectors when it comes back (which the demo configuration, matching by connector, does not follow). Scene 8 shows the same windows leaving a display and coming back.

## After recording

A clip that needs trimming or speeding up is edited from its MP4, then `make.sh` again. Watch every clip frame by frame before it is published: no name, place, address or serial number on it.

`dbg/demo/config.sh off` puts your configuration back.
