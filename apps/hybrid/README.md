# SONIT hybrid player scaffold

A standalone C++/Python player stack: a persistent Python data sidecar, a
POSIX-pipe JSON bridge in C++, and an FTXUI three-pane interface. It is
deliberately separate from the existing SONIT terminal client, so the root
`CMakeLists.txt` and its tests are untouched.

## What is here

| Path | Phase | Purpose |
| --- | --- | --- |
| `CMakeLists.txt` | 1 | FetchContent FTXUI, system libmpv, nlohmann-json |
| `backend.py` | 2 | Line-delimited JSON sidecar over the local audio library |
| `src/sidecar.*` | 3 | `fork`/`dup2`/`execvp`, id-matched request/response bridge |
| `src/player.*` | 4 | libmpv event thread, queue, EOF advance, 75% pre-fetch |
| `src/ui.*` | 5 | FTXUI panes, async search worker, player event bridge |
| `src/ui_main.cpp` | 5 | `hybrid-ui` entry point |
| `src/main.cpp` | 6 | Smoke harness: ping, search, resolve without a UI |
| `src/player_smoke.cpp` | 6 | Headless playback harness (`ao=null`) |
| `tests/player_smoke.py` | 4 | Generated tones; asserts auto-advance and pre-fetch |
| `tests/ui_smoke.py` | 5 | Pseudo-terminal test: paint, play, quit |

## Build

```bash
cmake -S apps/hybrid -B build/hybrid
cmake --build build/hybrid
ctest --test-dir build/hybrid --output-on-failure
```

FTXUI is fetched only when `HYBRID_BUILD_UI=ON` (the default). Skip the clone
while working on the backend with `-DHYBRID_BUILD_UI=OFF`.

## Run the interface

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-ui apps/hybrid/backend.py
```

`hybrid-ui` takes an optional backend path and the flags `--python`,
`--ao DRIVER`, and `--speed FACTOR`. The interface fills the library list on
startup with an empty search.

Keys:

| Key | Action |
| --- | --- |
| `/` | focus the search box |
| `Enter` (in search) | run the search |
| `Esc` | leave the search box |
| `Tab` | cycle focus |
| `Up` / `Down` | move through results |
| `Enter` (in results) | play the selected track and queue the rest |
| `Space` | play/pause |
| `n` | next track |
| `q` | quit (when the search box is not focused) |
| `Ctrl+C` | quit from anywhere |

The top pane is the search input, the middle is the library/queue, and the
bottom bar shows the current title, artist, progress and playback state.

## Run the smoke harnesses

Sidecar only: point it at a library and a query. With no `SONIT_LIBRARY` it
indexes `~/Music`; a missing directory simply yields zero tracks.

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-smoke \
    apps/hybrid/backend.py --query "something"
```

Playback, through libmpv, with no audio device:

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-player-smoke \
    apps/hybrid/backend.py --query "something" --ao null --speed 2
```

Drop `--ao null` to use the normal audio output. `--timeout` and `--limit`
bound the run. The harness prints `[start]`, `[prefetch]`, `[finished]`, and a
final `[state]` line.

## Playback engine

`Player` owns one libmpv handle (`vid=no`, `idle=yes`, `ytdl=no`) and a queue.
Its event thread is the only reader of mpv events:

- `time-pos`, `duration`, `pause`, `idle-active` and `media-title` are observed
  and folded into `PlayerState`.
- On `MPV_EVENT_END_FILE` with reason EOF, the queue advances. The last track
  ends with the `on_finished` callback.
- When the current track passes 75% of its duration, a worker thread calls the
  resolver for the next track and stores the URL against that track's id.
  `advance_to_next` consumes a matching URL, so the transition does not block
  on resolution. A miss falls back to resolving synchronously.
- `resolve_track` uses an optional `Resolver` override, else the sidecar's
  `resolve` command. The engine never calls yt-dlp or any extraction tool.

Callbacks (`on_track_started`, `on_finished`, `on_error`, `on_prefetched`) run
on player threads: `on_prefetched` on the pre-fetch worker, the rest on the
event thread. Keep them short and hand work back to the UI loop.

The headless test writes two WAV tones into a temporary library and asserts
that both tracks start, the second is pre-fetched, and the queue finishes. It
runs with `ao=null`, so it needs no sound card.

## Interface

`Ui` owns the sidecar and the player. Two helper threads keep the interface
responsive:

- The search thread waits for a query, calls the sidecar's `search` command,
  and hands the result back through a version counter.
- The ticker posts a redraw four times a second while a track is playing, so
  the progress gauge advances between player callbacks.

Player callbacks and the search thread only call `ScreenInteractive::PostEvent`;
shared lists are copied under a mutex and applied on the interface thread.
Quitting stops the ticker, clears the player callbacks, stops the player and
the sidecar, and only then joins the search thread. Stopping the sidecar first
makes an in-flight search fail fast instead of holding up shutdown.

Starting a track (`Enter` in the results) calls `Player::set_queue` on the
interface thread. Local files resolve immediately; a provider with network
latency should move that call behind a worker like the search thread.

`tests/ui_smoke.py` drives the real binary through a pseudo-terminal: it waits
for the list to paint, presses `Enter` to start a generated tone, waits for
the `Playing` state, and sends `q`. It uses `ao=null`, so it needs no audio
device.

## Wire protocol

One JSON object per line in each direction.

Request:

```json
{"request_id": 7, "cmd": "search", "query": "blue", "limit": 10}
```

Reply:

```json
{"request_id": 7, "ok": true, "result": [{"id": "/music/x.flac", "title": "x", "artist": "y"}]}
{"request_id": 7, "ok": false, "error": "not a playable local track: /etc/passwd"}
```

`request_id` is the bridge's correlation key. It is separate from a track's
`id` on purpose: reusing one key for both would let the transport overwrite the
payload.

Commands: `ping`, `search`, `playlists`, `resolve`, `shutdown`.

`resolve` accepts an id produced by `search` and must return a local
`file://`-style path. It rejects anything outside the indexed audio set. This
is the seam where a real provider plugs in; the bridge, the player, and the UI
do not care what is behind it.

## Notes

- The reader thread matches replies by id, so slow commands do not block
  unrelated ones. A `"ok": false` reply becomes a `std::runtime_error` in C++.
- `SIGPIPE` is ignored in the parent so a dead worker surfaces as a normal
  write error instead of terminating the UI.
- stdout is protocol-only; the backend logs to stderr.
- `duration` is `0` until a tag reader is added in Phase 4/5.
