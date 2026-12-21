#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export HOME="$tmp" XDG_CONFIG_HOME="$tmp/settings" XDG_DATA_HOME="$tmp/share" MPVL_BUILD_DIR="$1"
export PATH="$tmp/.local/bin:/usr/bin:/bin"
unset MPV_HOME MPVL_VIEW
bash "$root/install.sh"
ml version
mpvl doctor
mkdir "$tmp/movies"
touch "$tmp/movies/A movie.mp4"
ml add "$tmp/movies" --movies
echo '# preserve this' >>"$tmp/settings/mpvl/config.toml"
bash "$root/install.sh"
grep -q 'preserve this' "$tmp/settings/mpvl/config.toml"
ml list | grep -q 'A movie'
bash "$root/install.sh" --uninstall
[[ ! -e "$tmp/.local/bin/mpvl" && ! -L "$tmp/.local/bin/ml" && ! -e "$tmp/settings/mpv/scripts/mpvl.so" ]]
[[ -e "$tmp/settings/mpvl/config.toml" && -e "$tmp/share/mpvl/library.db" ]]
echo original >"$tmp/.local/bin/ml"
bash "$root/install.sh"
grep -q original "$tmp/.local/bin/ml"
bash "$root/install.sh" --uninstall
grep -q original "$tmp/.local/bin/ml"
