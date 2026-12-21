#!/usr/bin/env bash
# Uses real mpv, its normal script loader, and a temporary library.
set -euo pipefail
cli=$(realpath "$1")
plugin=$(realpath "$2")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export HOME="$tmp" XDG_CONFIG_HOME="$tmp/config" XDG_DATA_HOME="$tmp/data"
unset MPV_HOME MPVL_VIEW
cd "$tmp"
mkdir -p config/mpv/scripts config/mpvl shows/Subs/Example.S01E01
cp "$plugin" config/mpv/scripts/mpvl.so
printf 'vo=null\nao=null\nosd-level=0\n' > config/mpv/mpv.conf
printf '[playback]\nminimum_progress = 1\nresume_rewind = 1\nsave_interval = 1\n' > config/mpvl/config.toml
ffmpeg -loglevel error -f lavfi -i 'color=black:s=96x64:r=10:d=60' -c:v ffv1 shows/Example.S01E01.mkv
cp shows/Example.S01E01.mkv shows/Example.S02E01.mkv
printf '1\n00:00:00,000 --> 00:00:04,000\nTest subtitle\n' >shows/Subs/Example.S01E01/English.srt
"$cli" add shows --shows
db="$XDG_DATA_HOME/mpvl/library.db"

cat >config/mpv/scripts/driver.lua <<'LUA'
local t = 0.45
local function step(callback, delay)
    t = t + (delay or 0.14)
    mp.add_timeout(t, function()
        if type(callback) == "string" then mp.command(callback) else callback() end
    end)
end
local get = mp.get_property
if os.getenv("MPVL_VIEW") == "shows" then
    for _,key in ipairs({"?", "?", "l", "l", "ENTER"}) do step("keypress "..key) end
    step(function()
        assert(get("filename") == "Example.S01E01.mkv")
        assert(get("track-list/count") == "2")
    end, 0.55)
    step("seek 31 absolute+exact")
    step("set pause yes", 0.3)
else
    step(function()
        local position = mp.get_property_number("time-pos")
        assert(get("filename") == "Example.S01E01.mkv")
        assert(position >= 29 and position < 34)
    end)
    step("seek 59.7 absolute+exact")
    step(function() assert(get("idle-active") == "yes") end, 1)
    step("keypress ENTER")
    step(function() assert(get("filename") == "Example.S02E01.mkv") end, 0.5)
    step("keypress Alt+l")
    step(function() assert(get("pause") == "yes") end, 0.35)
    step("keypress q")
    step(function() assert(get("pause") == "no") end)
end
step(function() print("Playback checks passed") mp.command("quit") end)
LUA
player() {
    timeout 12 "$cli" "$1" >log 2>&1 && grep -q 'Playback checks passed' log || { cat log; exit 1; }
}
player shows
[[ $(sqlite3 "$db" 'SELECT position BETWEEN 30 AND 33 AND completed=0 AND watched_seconds<10 FROM media WHERE season=1') == 1 ]]
player resume
[[ $(sqlite3 "$db" 'SELECT completed FROM media WHERE season=1') == 1 ]]

# A mixed season becomes watched, then a second press clears it. Other
# seasons and shows are outside the selection, even with the same episode number.
touch shows/Example.S01E02.mkv shows/Example.S01E03.mkv shows/Other.S01E01.mkv
"$cli" scan
sqlite3 "$db" 'UPDATE media SET position=24, watched_seconds=12, last_played=123 WHERE episode=2'
cat >config/mpv/scripts/driver.lua <<'LUA'
mp.add_timeout(0.5, function() mp.command("keypress l") end)
mp.add_timeout(0.7, function() mp.command("keypress w") end)
mp.add_timeout(1.0, function() print("Playback checks passed") mp.command("quit") end)
LUA
season="title='Example' AND season=1"
player shows
[[ $(sqlite3 "$db" "SELECT sum(completed) FROM media WHERE $season") == 3 ]]
[[ $(sqlite3 "$db" "SELECT sum(completed) FROM media WHERE NOT ($season)") == 0 ]]
[[ $(sqlite3 "$db" 'SELECT position=24 AND watched_seconds=12 AND last_played=123 FROM media WHERE episode=2') == 1 ]]
player shows
[[ $(sqlite3 "$db" "SELECT sum(completed)=0 AND sum(position)=0 FROM media WHERE $season") == 1 ]]
[[ $(sqlite3 "$db" 'SELECT watched_seconds=12 AND last_played=123 FROM media WHERE episode=2') == 1 ]]
