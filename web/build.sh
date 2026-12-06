#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:-$root/build-wasm}"
[[ "$out" = /* ]] || out="$root/$out"
commit="${2:-$(git -C "$root" rev-parse HEAD)}"
[[ "$commit" =~ ^[a-zA-Z0-9_-]{1,64}$ ]] || { printf 'Invalid release version\n' >&2; exit 1; }
boost="${HC_BOOST_INCLUDE:-/usr/include}"
font="${HC_WEB_FONT:-$(fc-match -f '%{file}' 'DejaVu Sans')}"
export EM_CACHE="${EM_CACHE:-$out/emscripten-cache}"
export EMCC_CORES="${EMCC_CORES:-1}"

emcmake cmake -S "$root" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  "-DHC_BOOST_INCLUDE=$boost" "-DHC_WEB_FONT=$font"
cmake --build "$out" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-1}"
ctest --test-dir "$out" --output-on-failure

site="$out/site"
release="$site/releases/$commit"
mkdir -p "$release" "$site/licenses"
install -m 644 "$out/bundle"/hyperbolicraft.{js,wasm,data} "$root/web/boot.mjs" "$release/"
install -m 644 "$root/web/index.html" "$root/assets/grass.png" "$site/"
install -m 644 "$root/assets/LICENSE" "$site/licenses/Textures.txt"
install -m 644 "$root/web/DejaVu-LICENSE" "$site/licenses/DejaVu.txt"
printf '{"commit":"%s"}\n' "$commit" > "$site/version.json"
touch "$site/.nojekyll"
printf 'Web bundle at %s\n' "$site"
