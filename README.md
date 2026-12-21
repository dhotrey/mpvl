<p align="center">
  <img src="docs/mpvl.svg" width="264" alt="mpvl">
</p>

<p align="center">
  <strong>A local movie and TV library for <a href="https://mpv.io/">mpv</a>.</strong><br>
  Browse by season, search by title and pick up where you left off.
</p>

<p align="center">
  <a href="#install">Install</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#shortcuts">Shortcuts</a> ·
  <a href="https://github.com/dhotrey/mpvl/releases">Releases</a>
</p>

![Continue watching in mpvl, showing playback progress for movies and episodes](docs/library.png)

Press <kbd>Alt</kbd> + <kbd>L</kbd> in mpv to open your library.
mpvl saves your place even when you open an episode from your file manager.
At the end of each episode, **Up next** waits for you to press play.

## Install

**Linux x86-64** · Requires [mpv](https://mpv.io/installation/) with native plugin support.

```sh
curl -fsSL https://github.com/dhotrey/mpvl/releases/latest/download/install.sh | bash
```

<details>
<summary>Build from source</summary>

Requires CMake 3.22+, a C++23 compiler with `std::format` support, Boost headers and SQLite 3.38+.

```sh
git clone https://github.com/dhotrey/mpvl.git
cd mpvl
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
bash install.sh
```

</details>

## Quick start

```sh
mpvl add ~/media/shows --shows
mpvl add ~/media/movies --movies
mpvl
```

`ml` is short for `mpvl`.

```sh
ml resume        # Continue the last unfinished video
ml shows         # Browse TV shows
ml movies        # Browse movies
ml scan          # Refresh your library
ml config edit   # Change shortcuts and playback settings
ml help          # List all commands
```

## Shortcuts

| Key | Action |
| --- | --- |
| `j` / `k` | Move down / up |
| `l` / `h` | Open / go back |
| `/` | Search across movies and episodes |
| `Enter` | Play or resume |
| `R` | Play from the beginning |
| `w` | Toggle watched status for a video or season |
| `?` | Show all shortcuts |
| `q` | Close the library or quit when idle |
