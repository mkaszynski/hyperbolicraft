#!/usr/bin/env bash
set -euo pipefail

game=${1:-./build-release/hyperbolicraft}
output=${2:-screenshots/validation}
shift "$(($# < 2 ? $# : 2))"

if ! command -v xvfb-run >/dev/null || ! command -v Xvfb >/dev/null; then
    printf '%s\n' 'Headless validation requires Xvfb and xvfb-run.' >&2
    exit 1
fi

exec env -u DISPLAY -u WAYLAND_DISPLAY -u NIXOS_OZONE_WL -u WAYLAND_SOCKET \
    xvfb-run -a env HYPERBOLICRAFT_HEADLESS_SMOKE=1 SDL_VIDEODRIVER=x11 \
    SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1 "$game" --smoke "$output" "$@"
