#!/usr/bin/env bash
set -euo pipefail

mpvl=$(realpath "${1:-build/mpvl}")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp" XDG_CONFIG_HOME="$tmp/config" XDG_DATA_HOME="$tmp/data" LC_ALL=C
unset MPV_HOME
cd "$tmp"

expect() {
    local expected=$1 status=0
    shift
    "$mpvl" "$@" >out 2>err || status=$?
    if [[ "$status" != "$expected" ]]; then
        printf 'mpvl %s exited %d, expected %d\n' "$*" "$status" "$expected" >&2
        cat err out >&2
        exit 1
    fi
}

expect 0 --help
grep -Fq 'mpvl add' out
expect 0 add --help
grep -Fq -- '--movies' out
expect 0 help add
grep -Fq 'Usage: mpvl add' out
expect 0 --version
grep -Fq 'mpvl ' out
expect 2 scna
grep -Fq "Did you mean 'mpvl scan'?" err
expect 2 scan --bogus
grep -Fq 'Usage: mpvl scan' err
expect 2 add
expect 2 add . --movies --shows
expect 2 list extra
expect 2 config bad
expect 2 search ' '
expect 2 scan ''
expect 1 scan missing
grep -Fq 'missing' err
expect 1 scan
grep -Fq 'mpvl add' err
expect 1 shows
grep -Fq 'plugin' err

mkdir -p 'My Shows' Films 'Temporary'
touch 'My Shows/The.Show.S02E04.mkv' 'Films/A Movie (2020).mp4' 'Temporary/bonus.mp4'
expect 0 add './My Shows/' --shows
grep -Fq '1 added' out
expect 0 add --movies '~/Films'
expect 0 scan
[[ $(grep -c '1 unchanged' out) == 2 ]]
expect 0 list
grep -Fq 'S02E04' out
grep -Fq 'movie' out
expect 0 search 'THE SHOW'
grep -Fq 'S02E04' out
[[ $(wc -l < out) == 1 ]]
expect 0 scan Temporary
expect 0 list
grep -Fq 'bonus.mp4' out
expect 0 config
if grep -Fq 'Temporary' out; then exit 1; fi
expect 0 remove Temporary
expect 1 remove Temporary
expect 0 list
if grep -Fq 'bonus.mp4' out; then exit 1; fi
mv Films Missing
expect 1 scan
expect 0 list
grep -Fq 'A Movie' out
expect 0 remove Films
expect 0 list
if grep -Fq 'A Movie' out; then exit 1; fi
expect 0 remove 'My Shows'
[[ -f 'My Shows/The.Show.S02E04.mkv' ]]

# Exercise launcher and editor with isolated substitutes, without starting a real player.
mkdir -p bin "$XDG_CONFIG_HOME/mpv/scripts"
touch "$XDG_CONFIG_HOME/mpv/scripts/mpvl.so"
cat >bin/mpv <<'PLAYER'
#!/bin/sh
echo "$MPVL_VIEW $*"
PLAYER
chmod +x bin/mpv
export PATH="$tmp/bin:$PATH"
expect 0 doctor
expect 0
grep -Fq 'home --idle=yes' out
for view in shows movies resume; do
    expect 0 "$view"
    grep -Fq "$view --idle=yes" out
done

printf 'broken = [\n' >"$XDG_CONFIG_HOME/mpvl/config.toml"
expect 1 config
expect 0 help
export EDITOR='echo editing'
expect 0 config edit
grep -Fq "editing $XDG_CONFIG_HOME/mpvl/config.toml" out

settings="$XDG_CONFIG_HOME/mpvl/config.toml"
for setting in 'save_interval = 0' 'watched_threshold = 1.2' 'resume = "true"'; do
    printf '[playback]\n%s\n' "$setting" > "$settings"
    expect 1 config
    grep -q 'mpvl config edit' err
done
printf '[keybindings]\nopen = "k"\n' > "$settings"
expect 1 config
printf '[library]\nshows = [\n  "~/My Shows",\n]\n[playback]\nresume_rewind = 9 # custom\n' > "$settings"
mkdir "Été d'été"
expect 0 add "Été d'été" --movies
grep -Fq '9 # custom' "$settings"
expect 0 config
grep -Fq "Été d'été" out
expect 0 scan
expect 0 remove "Été d'été"
expect 0 config
grep -q 'resume_rewind = 9' out
