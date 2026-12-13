# SONIT

A Linux terminal music player. SONIT targets a full-screen, keyboard-and-mouse
client with deterministic playback state, themed rendering, Kitty artwork, and
a command palette.

> **Provider scope:** SONIT is designed around official provider integrations.
> A Premium subscription alone does not authorize third-party playback of
> provider audio, so SONIT does not strip ads or extract protected streams.
> See [`docs/provider-api.md`](docs/provider-api.md).

## Status

Implemented:

- Raw-mode terminal session with signal handling and guaranteed restoration
- Grapheme-aware cell layout and diffed ANSI rendering
- Themed player, timeline, queue, command palette, and help overlay
- Async Kitty graphics probe with an ANSI artwork fallback
- Deterministic demo playback fixture (`--demo`)

Scaffolded:

- `rust/providers` — provider crate for future integrations
- `apps/hybrid` — a separate C++/Python player stack (sidecar + libmpv + FTXUI)

## Build

Requirements: CMake 3.20+, a C++20 compiler, ICU, and terminfo.

```bash
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Run the fixture:

```bash
./build/sonit --demo          # deterministic demo, starts paused
./build/sonit --demo --plain  # skip Kitty graphics probing
```

Space toggles playback, `/` opens the command palette, `?` shows help, and
Ctrl+C quits. The full runtime contract is in
[`docs/terminal-runtime.md`](docs/terminal-runtime.md).

## Layout

| Path | Purpose |
| --- | --- |
| `apps/sonit` | Executable entry point |
| `apps/hybrid` | Standalone C++/Python player scaffold |
| `src/application` | Application-level orchestration |
| `src/domain` | Playback, library, queue, and provider models |
| `src/terminal` | Input, layout, rendering, theme, components, runtime, graphics |
| `src/audio`, `src/system`, `src/storage` | Audio, platform integration, persistence |
| `rust/providers` | Provider integrations |
| `tests` | Unit, integration, and pseudo-terminal tests |
| `docs` | Runtime and provider specifications |

## Hybrid player scaffold

`apps/hybrid` is independent of the main build. It pairs a persistent Python
data sidecar with a C++ POSIX-pipe bridge, a libmpv playback engine with queue
transitions, EOF auto-advance, next-track pre-fetch, and an FTXUI three-pane
interface. It currently indexes a local audio library by filesystem path; the
resolver is a deliberate seam for a future provider module.

```bash
cmake -S apps/hybrid -B build/hybrid
cmake --build build/hybrid --target hybrid-ui -j
ctest --test-dir build/hybrid --output-on-failure
```

Run it with `SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-ui
apps/hybrid/backend.py`.

See [`apps/hybrid/README.md`](apps/hybrid/README.md) for keys, the wire
protocol, and options.
