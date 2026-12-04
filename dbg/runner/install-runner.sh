#!/usr/bin/env bash
# install-runner.sh [owner/repo]: registers this machine as a GitHub Actions self-hosted runner for the
# repository (labels self-hosted, hyprland), as a systemd user service, and turns on the smoke workflow
# (repository variable SMOKE_RUNNER=true). Needs gh logged in with admin rights on the repository.
# Undo with: install-runner.sh --remove [owner/repo]
set -euo pipefail

remove=0
[ "${1:-}" = "--remove" ] && { remove=1; shift; }
repo=${1:-DavBoot01/hyprland-vdm}
dir=${VDM_RUNNER_DIR:-$HOME/.local/share/vdm-actions-runner}
unit=vdm-actions-runner.service

if [ "$remove" -eq 1 ]; then
    systemctl --user disable --now "$unit" 2>/dev/null || true
    rm -f "$HOME/.config/systemd/user/$unit"
    if [ -x "$dir/config.sh" ]; then
        token=$(gh api -X POST "repos/$repo/actions/runners/remove-token" -q .token)
        (cd "$dir" && ./config.sh remove --token "$token")
    fi
    gh variable delete SMOKE_RUNNER --repo "$repo" 2>/dev/null || true
    echo "Runner removed. $dir is left in place: delete it by hand if you want."
    exit 0
fi

for tool in gh podman curl tar; do command -v "$tool" >/dev/null || { echo "$tool is required"; exit 2; }; done
[ -e /dev/dri/renderD128 ] || echo "warning: no /dev/dri/renderD128, nested Hyprland needs a GPU"

mkdir -p "$dir" && cd "$dir"
if [ ! -x ./config.sh ]; then
    version=$(gh api repos/actions/runner/releases/latest -q .tag_name | sed 's/^v//')
    arch=$(uname -m | sed 's/x86_64/x64/; s/aarch64/arm64/')
    echo "Downloading actions-runner $version ($arch)"
    curl -fsSL "https://github.com/actions/runner/releases/download/v$version/actions-runner-linux-$arch-$version.tar.gz" | tar xz
fi

token=$(gh api -X POST "repos/$repo/actions/runners/registration-token" -q .token)
./config.sh --unattended --replace --url "https://github.com/$repo" --token "$token" \
    --name "$(hostname)-hyprland" --labels hyprland --work _work

mkdir -p "$HOME/.config/systemd/user"
cat >"$HOME/.config/systemd/user/$unit" <<UNIT
[Unit]
Description=GitHub Actions runner for $repo (hyprland-vdm smoke tests)
After=network-online.target

[Service]
WorkingDirectory=$dir
ExecStart=$dir/run.sh
Restart=on-failure
# Jobs run in a podman container; keep the runner itself low priority.
Nice=10

[Install]
WantedBy=default.target
UNIT
systemctl --user daemon-reload
systemctl --user enable --now "$unit"

podman build -q -t vdm-smoke "$(dirname "$(realpath "$0")")" >/dev/null
gh variable set SMOKE_RUNNER --body true --repo "$repo"
echo "Runner registered and started ($unit). The smoke workflow now runs on every push."
echo "To keep it running while you are logged out: loginctl enable-linger $USER"
