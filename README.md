# SONIT

A Linux terminal music player written in C++20.

This repository currently builds two targets:

- `sonit` — a custom full-screen terminal client with raw-mode session management, ICU grapheme layout, diffed ANSI output, Kitty album artwork, mouse hit-testing, and a command palette.
- `apps/hybrid` (`hybrid-ui`) — a standalone player built on `libmpv`, `libcurl`, OpenSSL, and FTXUI that plays local libraries, Subsonic/Navidrome, and Jellyfin streams directly, and acts as an MPRIS companion for YouTube Music.

> **Provider scope:** SONIT uses official provider APIs. A Premium subscription
> alone does not authorize third-party extraction of provider audio streams, so
> SONIT never strips ads or pulls raw YouTube audio into its own pipeline. See
> [`docs/provider-api.md`](docs/provider-api.md).

## Status

Terminal runtime (`sonit`):

- Raw-mode terminal session with `signalfd` handling, job-control suspend/resume, and guaranteed cleanup
- ICU grapheme-aware cell layout and diffed ANSI frame renderer
- SGR mouse routing across visible hit regions
- Themed player screen, timeline, queue, command palette, and help overlay
- Asynchronous Kitty graphics probe with an ANSI cover fallback
- Deterministic playback demo (`--demo`)

Standalone player (`apps/hybrid`):

- Single native C++20 binary (`hybrid-ui`) with no Python runtime or sidecar process
- In-process providers for local directories, OpenSubsonic/Navidrome, Jellyfin, and YouTube Data API v3
- Loopback Google OAuth 2.0 PKCE login (`0600` token store, auto-refresh, live sign-in/out from the UI)
- Official YouTube Music browser/PWA handoff paired with Linux MPRIS (`playerctl`) transport control
- Non-blocking `libmpv` playback engine with queue management, EOF auto-advance, and 75% next-track pre-fetch

Scaffolded:

- `rust/providers` — workspace crate reserved for future provider bindings

## Build (`sonit`)

Requirements: CMake 3.20+, a C++20 compiler, ICU (`uc`, `i18n`), and terminfo (`tinfo` or `ncurses`).

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Run the demo fixture:

```bash
./build/sonit --demo          # deterministic demo, starts paused
./build/sonit --demo --plain  # skip Kitty graphics probing
```

`Space` toggles playback, `/` opens the command palette, `?` opens help, and
`Ctrl+C` quits. The terminal lifecycle, layout pipeline, and input rules are
specified in [`docs/terminal-runtime.md`](docs/terminal-runtime.md).

## Layout

| Path | Purpose |
| --- | --- |
| `apps/sonit` | `sonit` executable entry point |
| `apps/hybrid` | Standalone `libmpv` + FTXUI player (`hybrid-ui`) |
| `src/application` | Application state and orchestration |
| `src/domain` | Playback, library, queue, and provider models |
| `src/terminal` | Session, input, layout, ANSI diffing, theme, components, Kitty graphics |
| `src/audio`, `src/system`, `src/storage` | Audio, platform integration, and persistence |
| `rust/providers` | Rust provider workspace scaffold |
| `tests` | Unit, integration, and pseudo-terminal tests |
| `docs` | Terminal runtime and provider scope specifications |

## Standalone player (`apps/hybrid`)

`apps/hybrid` has its own CMake build so it stays decoupled from the custom
terminal runtime while both evolve.

Requirements: CMake 3.20+, a C++20 compiler, `pkg-config`, `libmpv`, `libcurl`,
and OpenSSL (`nlohmann_json` and FTXUI are fetched automatically if not
installed).

```bash
cmake -S apps/hybrid -B build/hybrid
cmake --build build/hybrid -j
ctest --test-dir build/hybrid --output-on-failure
```

Point it at a local music folder, or launch it directly and press `g` to sign in
with Google:

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-ui
```

See [`apps/hybrid/README.md`](apps/hybrid/README.md) for Subsonic and Jellyfin
setup, Google OAuth configuration, CLI flags, and keybindings.
