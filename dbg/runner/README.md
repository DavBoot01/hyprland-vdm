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
| `next/run.sh [ref] [flags]` | `just smoke-next`: builds the `vdm-next` image (`next/Containerfile`, the smoke image with Hyprland built from source) and runs `in-container.sh` in it. See below. |
| `hyprpm/run.sh` | `just hyprpm-container`: builds the `vdm-hyprpm` image (`hyprpm/Containerfile`, the smoke image plus hyprpm and sudo) and runs `hyprpm/in-container.sh`: installs the committed plugin with hyprpm (`update`, `add`, `enable`, `reload`) under a configuration with the README's quick start, checks it, then starts a new Hyprland and checks that `hyprpm reload` at startup loads it. Needs the network. |
| `install-runner.sh` | Registers this machine as the repository's self-hosted runner. |

## Local use

```sh
just smoke-container        # same flags as `just smoke`: -r, -w, -p
just smoke-container -w
```

Needs podman and a GPU (`/dev/dri`). The first run builds the image (about 1 GB). Logs: `build/smoke/smoke-<flags>.txt`, the plugin log `vdm-<flags>.log`, Hyprland's `hyprland-<flags>.log`.

## Against another Hyprland

```sh
just smoke-next             # Hyprland's development branch
just smoke-next v0.57.0 -r  # a tag, a branch or a full commit, then the flags of `just smoke`
```

Tests the checkout with a Hyprland built from source, to find what the next release breaks before it is out, or to check an older release before pinning it in `hyprpm.toml`. The image replaces Arch's Hyprland, headers included, so the plugin cannot be built from a mix of two versions. The last line says what happened:

| Result | Exit status |
|---|---|
| passed | 0 |
| the plugin does not build, or tests fail | 1 |
| Hyprland does not build in the image: the plugin was not tested | 3 |

Hyprland's development branch changes every day and can be broken by itself, so this is run by hand and is not part of CI. When it needs a library that Arch does not package yet, add it to the list in `next/build.sh`. There is one image for each Hyprland commit, built the first time that commit is tested; remove old ones with `podman rmi` (`podman images vdm-next`). Logs: `build/smoke-next`, with the image's build in `image.log`.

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
