# Test runner

Everything needed to run the smoke tests away from the desktop: in a container, under a headless parent compositor, locally or on a GitHub Actions self-hosted runner.

## Why a container and a headless parent

The smoke test starts nested Hyprland instances with Hyprland's Wayland backend, so it needs a parent Wayland compositor and a GPU. Run from a desktop session, the nested instances open as windows on the screen. Here the parent is `mutter --headless` inside a container: nothing appears on the screen, no seat is needed, and the job sees only the checkout (read-only), the output directory and `/dev/dri`.

mutter, because Hyprland 0.57's Wayland backend needs `wl_compositor` 6 and `xdg_wm_base` 6: Weston 15 and wlroots compositors (Sway 1.12) offer 5. KWin (`kwin_wayland --virtual`) works too.

| File | Does |
|---|---|
| `Containerfile` | The `vdm-smoke` image: Arch Linux with Hyprland, mutter, kitty and the build and test tools. |
| `headless.sh <command…>` | Starts a headless mutter and runs the command with `WAYLAND_DISPLAY` pointing to it. |
| `in-container.sh [flags]` | Inside the image: builds a copy of `/src`, runs the unit tests, then `smoke_test.sh` with the flags. |
| `run.sh [flags]` | Builds the image and runs `in-container.sh` with podman. Output in `build/smoke` (or `$VDM_SMOKE_OUT`). |
| `hyprpm/run.sh` | `just hyprpm-container`: builds the `vdm-hyprpm` image (`hyprpm/Containerfile`, the smoke image plus hyprpm and sudo) and runs `hyprpm/in-container.sh`: installs the committed plugin with hyprpm (`update`, `add`, `enable`, `reload`) under a configuration with the README's quick start, checks it, then starts a new Hyprland and checks that `hyprpm reload` at startup loads it. Needs the network. |
| `install-runner.sh` | Registers this machine as the repository's self-hosted runner. |

## Local use

```sh
just smoke-container        # same flags as `just smoke`: -r, -w, -p
just smoke-container -w
```

Needs podman and a GPU (`/dev/dri`). The first run builds the image (about 1 GB). Logs: `build/smoke/smoke-<flags>.txt`, the plugin log `vdm-<flags>.log`, Hyprland's `hyprland-<flags>.log`.

## Continuous integration

Two workflows in `.github/workflows`:

- `ci.yml` runs on GitHub's runners, for every push and pull request: build and unit tests in an Arch Linux container. The plugin itself is built only when Arch ships Hyprland 0.57; otherwise only the core and its tests (`-DVDM_BUILD_PLUGIN=OFF`).
- `smoke.yml` runs the five smoke scenarios on a self-hosted runner with the labels `self-hosted` and `hyprland`, one at a time, each through `run.sh`. It runs only when the repository variable `SMOKE_RUNNER` is `true`.

### The self-hosted runner

```sh
dbg/runner/install-runner.sh            # register, start as a systemd user service, set SMOKE_RUNNER
dbg/runner/install-runner.sh --remove   # unregister, stop, unset SMOKE_RUNNER
```

It needs `gh` logged in with admin rights on the repository. The runner lives in `~/.local/share/vdm-actions-runner` and runs as your user while you are logged in (`loginctl enable-linger` keeps it running after logout).

**Safety.** The repository is public. A self-hosted runner runs the workflow's code as your user, so it must never take jobs from a fork:

- `smoke.yml` has no `pull_request` trigger, only `push` and `workflow_dispatch`, which only people with write access can cause. Pull requests from forks are tested by `ci.yml` on GitHub's runners alone.
- Keep the repository's *Settings → Actions → General → Fork pull request workflows* on "Require approval for all external contributors".
- Every job runs inside the container, with the checkout read-only. The runner process itself, however, has your user's rights: do not add jobs that run on the host.
