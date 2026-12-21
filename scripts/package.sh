#!/usr/bin/env bash
# Produce a matching downloadable installer and binary archive for a GitHub tag.
set -euo pipefail
[[ ${GITHUB_REPOSITORY:-} =~ ^[a-zA-Z0-9_.-]+/[a-zA-Z0-9_.-]+$ ]] || { echo 'Set GITHUB_REPOSITORY=owner/repo' >&2; exit 2; }
[[ ${GITHUB_REF_NAME:-} =~ ^v[0-9]+\.[0-9]+(\.[0-9]+)?$ ]] || { echo 'Expected a vX.Y or vX.Y.Z tag' >&2; exit 2; }
[[ $(uname -sm) == 'Linux x86_64' ]]
[[ $(build/mpvl version) == "mpvl ${GITHUB_REF_NAME#v}" ]] || { echo 'Version and tag differ.' >&2; exit 1; }
mkdir -p build/release
name=mpvl-linux-x86_64.tar.gz
url="https://github.com/$GITHUB_REPOSITORY/releases/download/$GITHUB_REF_NAME/$name"
{
    cat build/deps/dist/LICENSE
    printf '\nmpv client API\n'
    head -14 build/deps/mpv/client.h
    printf '\ntoml++\n'
    sed -n '26,41p' build/deps/toml.hpp
} >build/THIRD_PARTY.txt
tar -czf "build/release/$name" -C build mpvl mpvl.so LICENSE THIRD_PARTY.txt
hash=$(sha256sum "build/release/$name" | cut -d' ' -f1)
sed -e "s|^release_url=.*|release_url='$url'|" \
    -e "s|^release_sha256=.*|release_sha256='$hash'|" install.sh >build/release/install.sh
printf '%s  %s\n' "$hash" "$name" >build/release/SHA256SUMS
