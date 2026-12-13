# SONIT hybrid player scaffold

A standalone C++/Python player stack: a persistent Python data sidecar, a
POSIX-pipe JSON bridge in C++, and (once Phase 5 lands) an FTXUI interface.
It is deliberately separate from the existing SONIT terminal client, so the
root `CMakeLists.txt` and its tests are untouched.

## What is here

| Path | Phase | Purpose |
| --- | --- | --- |
| `CMakeLists.txt` | 1 | FetchContent FTXUI, system libmpv, nlohmann-json |
| `backend.py` | 2 | Line-delimited JSON sidecar over the local audio library |
| `src/sidecar.*` | 3 | `fork`/`dup2`/`execvp`, id-matched request/response bridge |
| `src/main.cpp` | 6 | Smoke harness: ping, search, resolve without a UI |

libmpv is linked now so Phase 4 can drop in without a build-system change. It
is not called yet.

## Build

```bash
cmake -S apps/hybrid -B build/hybrid
cmake --build build/hybrid
ctest --test-dir build/hybrid --output-on-failure
```

FTXUI is fetched only when `HYBRID_BUILD_UI=ON` (the default). Skip the clone
while working on the backend with `-DHYBRID_BUILD_UI=OFF`.

## Run the smoke harness

Point it at a library and a query. With no `SONIT_LIBRARY` it indexes
`~/Music`; a missing directory simply yields zero tracks.

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-smoke \
    apps/hybrid/backend.py --query "something"
```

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
