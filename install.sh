#!/usr/bin/env bash
set -euo pipefail

# The release job fills these in so a downloaded installer fetches its own tag.
release_url=''
release_sha256=''

main() {
    local bin="$HOME/.local/bin"
    local config="${XDG_CONFIG_HOME:-$HOME/.config}"
    local scripts="${MPV_HOME:-$config/mpv}/scripts"
    local data="${XDG_DATA_HOME:-$HOME/.local/share}/mpvl"
    local marker="$data/installation"
    local source
    if [[ ${1:-} == --uninstall ]]; then
        [[ -f "$marker" ]] || { echo 'No mpvl installation found.'; return; }
        if [[ $(readlink "$bin/ml" || true) == mpvl ]]; then unlink "$bin/ml"; fi
        rm -f -- "$bin/mpvl" "$scripts/mpvl.so" "$marker"
        echo 'Removed mpvl. Configuration, library, and watch history were kept.'
        return
    fi
    if [[ $# != 0 ]]; then echo 'Usage: bash install.sh [--uninstall]' >&2; return 2; fi
    if [[ $(uname -s) != Linux ]] || ! command -v mpv >/dev/null; then
        echo 'Install a Linux build of mpv with native plugin support first.' >&2
        return 1
    fi
    if [[ ! -f "$marker" && ( -e "$bin/mpvl" || -L "$bin/mpvl" || -e "$scripts/mpvl.so" || -L "$scripts/mpvl.so" ) ]]; then
        echo 'Existing mpvl files found outside this installer. Move them aside before installing.' >&2
        return 1
    fi
    tmp=$(mktemp -d)
    trap 'rm -rf -- "$tmp"' EXIT
    if [[ -n $release_url ]]; then
        if [[ $(uname -m) != x86_64 ]]; then
            echo 'This release is for Linux x86-64. Build from source on other architectures.' >&2
            return 1
        fi
        curl -fsSL "$release_url" -o "$tmp/mpvl.tar.gz"
        printf '%s  %s\n' "$release_sha256" "$tmp/mpvl.tar.gz" | sha256sum --check --status || {
            echo 'mpvl release checksum mismatch. Installation stopped.' >&2
            return 1
        }
        tar -xzf "$tmp/mpvl.tar.gz" -C "$tmp" mpvl mpvl.so LICENSE THIRD_PARTY.txt
        source="$tmp"
    else
        source=${MPVL_BUILD_DIR:-$(dirname "${BASH_SOURCE[0]}")/build}
    fi
    if [[ ! -x "$source/mpvl" || ! -f "$source/mpvl.so" ]]; then
        echo 'Build the project first with cmake -S . -B build && cmake --build build' >&2
        return 1
    fi
    "$source/mpvl" version
    # Probe the exact module in a headless player without loading the user's scripts.
    if ! XDG_DATA_HOME="$tmp" XDG_CONFIG_HOME="$tmp" MPVL_VIEW='' timeout 8 mpv \
            --no-config --load-scripts=no --vo=null --ao=null --script="$source/mpvl.so" \
            --frames=1 'av://lavfi:color=size=16x16:duration=0.1' >"$tmp/check.log" 2>&1 ||
            grep -Eiq 'could not load|failed to load|error loading|loading.*failed|undefined symbol|cannot open shared object' "$tmp/check.log"; then
        cat "$tmp/check.log" >&2
        echo 'Could not load mpvl in this mpv build.' >&2
        return 1
    fi
    mkdir -p "$bin" "$scripts" "$config/mpvl" "$data"
    if [[ ! -e "$config/mpvl/config.toml" && ! -L "$config/mpvl/config.toml" ]]; then
        "$source/mpvl" config >"$tmp/default.toml"
        install -m 600 "$tmp/default.toml" "$config/mpvl/config.toml"
    fi
    # Rename staged files so upgrades never truncate a module already loaded by mpv.
    install -m 755 "$source/mpvl" "$bin/.mpvl.new.$$"
    install -m 644 "$source/mpvl.so" "$scripts/.mpvl.new.$$"
    mv -fT "$bin/.mpvl.new.$$" "$bin/mpvl"
    mv -fT "$scripts/.mpvl.new.$$" "$scripts/mpvl.so"
    install -m 644 "$source/LICENSE" "$data/LICENSE"
    if [[ -f "$source/THIRD_PARTY.txt" ]]; then install -m 644 "$source/THIRD_PARTY.txt" "$data/THIRD_PARTY.txt"; fi
    touch "$marker"
    if [[ ! -e "$bin/ml" && ! -L "$bin/ml" ]] && ! command -v ml >/dev/null; then
        ln -s mpvl "$bin/ml"
    elif [[ $(readlink "$bin/ml" || true) != mpvl ]]; then
        echo 'Keeping your existing ml command. Use mpvl instead.'
    fi
    if [[ ":$PATH:" != *":$bin:"* ]]; then echo "Add $bin to your PATH to run mpvl."; fi
    printf 'Installed %s and %s\n' "$bin/mpvl" "$scripts/mpvl.so"
    printf 'Run mpvl add ~/media/shows --shows, then mpvl. Press ? for help.\n'
}
main "$@"
