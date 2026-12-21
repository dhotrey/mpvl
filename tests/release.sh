#!/usr/bin/env bash
# Exercise the release installer through stdin with a local archive instead of GitHub.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp" XDG_CONFIG_HOME="$tmp/config" XDG_DATA_HOME="$tmp/data"
unset MPV_HOME MPVL_VIEW
cd "$tmp"
cp "$root/install.sh" .
mkdir -p build/deps
cp "$1/mpvl" "$1/mpvl.so" "$1/LICENSE" build/
cp -r "$1/deps/dist" "$1/deps/mpv" "$1/deps/toml.hpp" build/deps/
export GITHUB_REPOSITORY=dhotrey/mpvl GITHUB_REF_NAME=v1.1
bash "$root/scripts/package.sh"
cd build/release
sha256sum --check SHA256SUMS
archive=mpvl-linux-x86_64.tar.gz
url="https://github.com/$GITHUB_REPOSITORY/releases/download/$GITHUB_REF_NAME/$archive"
grep -Fq "$url" install.sh
sed "s|^release_url=.*|release_url='file://$PWD/$archive'|" install.sh > test.sh
bash <test.sh
cmp ../mpvl "$HOME/.local/bin/mpvl"
cmp ../mpvl.so "$XDG_CONFIG_HOME/mpv/scripts/mpvl.so"
cmp "$root/LICENSE" "$XDG_DATA_HOME/mpvl/LICENSE"
echo damaged >>"$archive"
if bash <test.sh >log 2>&1; then exit 1; fi
grep -q 'checksum mismatch' log
cmp ../mpvl "$HOME/.local/bin/mpvl"
