# Working on mpvl

This is the repository guide for coding agents. Read it before changing code;
keep it current when architecture, workflows, or project constraints change.
Use a root `AGENTS.md` for shared context. Add scoped `AGENTS.md` files only when
a subtree needs different instructions; no `.agents/` framework is needed here.

## Product and scope

mpvl is an offline, local media library for mpv. `mpvl` (or the installed `ml`
symlink) indexes videos, browses shows/seasons/movies, and stores watch progress
in SQLite. The native `mpvl.so` plugin provides the menu and playback tracking.

Preserve these deliberate choices:

- C++23 for both CLI and plugin, with a shared static core. No Python backend,
  Lua application layer, daemon, or CLI-to-plugin serialization protocol.
  Lua in the playback tests is only an mpv test driver.
- SQLite is the shared persistent state; the CLI and plugin access it directly.
  mpv owns playback. Duration is learned during playback, without probing every
  indexed file.
- Runtime works offline. Metadata providers, artwork services, online matching,
  and ffprobe-based indexing are outside the current scope.
- Playback responsiveness and fast incremental scans are first-class concerns.
  Keep filesystem traversal and database waits out of the plugin event loop.
- Up Next offers the next local episode and waits for user input. Do not turn
  this into autoplay. It can cross seasons and surface gaps in the collection.
- Unknown filenames remain browsable as `other` videos. Do not reject a file
  just because it does not match the episode naming conventions.
- The UI uses Vim-style navigation, `Alt+l` to open, and `?` for help. Library
  bindings should shadow normal mpv bindings only while the menu is open.
- Keep the README concise and focused on installation and use. Put developer
  explanations here or in focused documentation, not back into the README.

## Where to look

| Path | Responsibility |
| --- | --- |
| `src/core.hpp` | Shared types, configuration defaults, database API, season watch changes |
| `src/config.cpp` | XDG paths, TOML parsing/validation, configuration creation and root edits |
| `src/indexer.hpp`, `src/indexer.cpp` | Filename parsing, traversal, subtitles, incremental scans and rename detection |
| `src/database.cpp` | SQLite RAII wrappers, schema/migrations, queries, scan transactions and watch writes |
| `src/cli.cpp` | Argtable3 commands, usage/errors, launching mpv, editor and doctor |
| `src/menu.hpp` | Menu/page state, filtering/grouping, season toggling and ASS rendering |
| `src/plugin.cpp` | Native entry point, storage worker, mpv events, bindings, resume and Up Next |
| `CMakeLists.txt`, `cmake/Dependencies.cmake` | Targets, test registration and pinned build dependencies |
| `install.sh`, `scripts/package.sh` | Local/release installation, uninstall and release archive generation |
| `.github/workflows/build.yml` | Tag-triggered build, tests, packaging and GitHub release |
| `tests/` | C++ core tests and shell integration tests |
| `docs/` | Logo and screenshot used by the README |

## Build and validate

Run from the repository root:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

If the checkout was moved or renamed, configure a fresh build directory: CMake
and CTest files cache absolute paths. Do not trust an old build tree after a move.

Requirements: CMake 3.22+, a C++23 compiler/standard library with `std::format`,
Boost headers, and SQLite 3.38+ library. CMake fetches pinned, hash-checked
Argtable3, toml++, and mpv client headers into `build/deps`; it fetches a SQLite
header if the system development header is absent. Initial configuration needs
network access unless these downloads are already cached.

Outputs are `build/mpvl` and `build/mpvl.so`; `mpvl-core` is linked statically
into each. The plugin resolves mpv API symbols from the host player, rather than
linking a standalone libmpv player. Native plugin support in mpv is required.

CTest coverage:

- `indexer`: parsing, subtitle association, incremental updates, renames,
  overlapping roots, missing media and incomplete scans.
- `cli`: usage, errors, roots, configuration preservation, launcher and editor.
- `install`: installation, reinstallation, uninstall and existing `ml` commands.
- `release`: archive, generated installer and checksum failure handling.
- `playback`: real headless mpv, resume, subtitles, Up Next, menu pause/restore
  and season-wide watched toggling.

The latter three require mpv; `release` is registered on x86-64, and `playback`
also requires ffmpeg and the sqlite3 CLI. Check `ctest --test-dir build -N` so a
passing subset is not mistaken for full integration coverage. Run relevant
tests for the change; use the full suite for changes spanning components.
Documentation-only edits need link/path/command review, not a rebuild.

The tests isolate their state in temporary directories. For manual experiments,
use temporary XDG configuration/data paths and an isolated mpv configuration;
do not use the user's real watch database as a test fixture. Test the freshly
built plugin explicitly: an already installed copy may be older than the build.
`bash install.sh` installs into the user's environment; it is not a build step.

## Data and concurrency invariants

- Configuration: `$XDG_CONFIG_HOME/mpvl/config.toml`, defaulting to
  `~/.config/mpvl/config.toml`. Database: `$XDG_DATA_HOME/mpvl/library.db`,
  defaulting to `~/.local/share/mpvl/library.db`. `MPV_HOME` can override the mpv
  configuration directory used for the installed plugin.
- `add` remembers a root and scans it; `scan <dir>` indexes it once without
  saving that root in TOML. `remove` removes the source association, never media
  files. Missing media retains its database row and watch history.
- `media` holds file identity and watch data; `sources` tracks availability per
  root so overlapping roots work. Schema changes belong in versioned migrations
  using `PRAGMA user_version`; newer unsupported schemas are rejected.
- Scan writes must not overwrite progress. Traverse before taking the database
  writer lock, then apply changes transactionally. Preserve WAL mode, the busy
  timeout, prepared statement binding, and rollback on failure.
- Unchanged files are recognized by filesystem attributes. Rename recovery is
  conservative and uses device/inode/size/mtime, not a guessed title match.
  Do not promise identity preservation for arbitrary replacement files or moves
  across filesystems.
- An incomplete directory walk must not infer missing files or renames. Report
  warnings while retaining previously indexed availability.
- The plugin's `Storage` worker owns its SQLite connection and processes jobs
  in order. Replies are delivered on the plugin thread, which owns menu and
  playback state. Retain request/generation checks against stale async replies
  and drain queued saves at shutdown.
- Track actual watched time separately from playback position; seeking forward
  must not count the skipped interval as time watched. Save on pause/end/quit
  and periodically. Respect explicit mpv start/resume choices.
- Season `w` toggles all available episodes for the selected show and season:
  mixed becomes watched, fully watched becomes unwatched and clears positions.
  This bulk operation preserves watched time and last-played timestamps. Update
  the active playback state too, so a later save cannot undo the toggle.
- Escape filename/title content before embedding it in ASS overlays. Menu rows
  can hold pointers into the library snapshot; avoid invalidating them while
  handling a selection or rebuilding a page.

## Editing and distribution

Follow `.clang-format` (LLVM, four-space indentation, 110 columns), existing
RAII patterns, and the small `mpvl` namespace API. Keep changes focused. CLI
usage errors return 2, runtime failures return 1, and help remains accessible
with malformed configuration. Root edits preserve other TOML settings/comments.

The installer places the executable in `~/.local/bin`, the plugin in mpv's
`scripts/`, and creates `ml` only if that command is free. Preserve existing
commands/configuration and keep library/watch data on uninstall.

Release packaging assumes `build/` and requires `GITHUB_REPOSITORY=owner/repo`
and `GITHUB_REF_NAME=vX.Y` (or `vX.Y.Z`); the binary version must match the tag.
It generates a Linux x86-64 archive, tag-specific installer and `SHA256SUMS`.
For a version bump, check `CMakeLists.txt`, the exact tag filter in the workflow,
and the fixture tag in `tests/release.sh` together. The workflow verifies the
tagged commit belongs to `master`; ordinary branch pushes do not run it.
Do not create tags or publish releases unless the current task requests that.
