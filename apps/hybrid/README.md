# SONIT player (`apps/hybrid`)

A standalone native **C++20** terminal music player built on `libmpv`, `libcurl`,
`OpenSSL`, `nlohmann_json`, and `FTXUI`. **Zero Python at runtime** and no
sidecar subprocess—everything runs inside a single native binary (`hybrid-ui`).

## What is here

| Path | Purpose |
| --- | --- |
| `CMakeLists.txt` | System `libmpv`, `libcurl`, `openssl`, `nlohmann-json`, FetchContent `FTXUI` |
| `src/providers/common.*` | Shared models, URL encoding/redaction, ID validation, config paths |
| `src/providers/crypto.*` | OpenSSL 3 CSPRNG, MD5 salted tokens, SHA-256 PKCE `S256` |
| `src/providers/http_client.*` | Cancellable `libcurl` HTTP(S) client |
| `src/providers/local_provider.*` | Local filesystem library scanner (`SONIT_LIBRARY` / `~/Music`) |
| `src/providers/subsonic_provider.*` | OpenSubsonic / Subsonic v1.16.1 REST client (Navidrome, Gonic, Airsonic) |
| `src/providers/jellyfin_provider.*` | Jellyfin REST client (API key or username/password) |
| `src/providers/google_auth.*` | Google OAuth 2.0 PKCE loopback login, `0600` token store, auto-refresh |
| `src/providers/youtube_music_provider.*` | Official YouTube Data API v3 Liked Songs, Playlists, and Music search |
| `src/providers/mpris.*` | Official YouTube Music browser/PWA handoff & Linux MPRIS (`playerctl`) |
| `src/providers/provider_service.*` | Thread-safe in-process provider facade with live sign-in hot-swap |
| `src/player.*` | `libmpv` event thread, non-blocking load worker, queue, EOF advance, 75% pre-fetch |
| `src/ui.*`, `src/ui_main.cpp` | `hybrid-ui` standalone binary (FTXUI + `--google-login`/`--google-status`/`--google-logout`) |
| `src/main.cpp` | `hybrid-smoke` CLI harness and native self-tests |
| `src/player_smoke.cpp` | Headless `libmpv` playback harness (`ao=null`) |
| `tests/*.py` | Offline mock-server & PTY test harnesses (test-only) |

## Build

Requirements: CMake 3.20+, C++20 compiler, `libmpv`, `libcurl`, `openssl`, `pkg-config`.

```bash
cmake -S apps/hybrid -B build/hybrid
cmake --build build/hybrid -j
ctest --test-dir build/hybrid --output-on-failure
```

Skip FTXUI while working on headless targets with `-DHYBRID_BUILD_UI=OFF`.

## Run

Local library (default fallback when no remote provider is configured):

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-ui
```

Navidrome / OpenSubsonic / Subsonic:

```bash
SONIT_SUBSONIC_URL="https://music.example.com" \
SONIT_SUBSONIC_USER="alice" \
SONIT_SUBSONIC_PASSWORD="your-password" \
./build/hybrid/hybrid-ui
```

Jellyfin (API key or username + password):

```bash
SONIT_JELLYFIN_URL="https://jellyfin.example.com" \
SONIT_JELLYFIN_API_KEY="your-api-key" \
./build/hybrid/hybrid-ui
```

Google / YouTube Music Companion (official YouTube Data API v3 + official player handoff + Linux MPRIS):

- **OS / distro packaging (e.g. ArchTitan OS):** Ship one verified Google Desktop OAuth JSON at `/usr/share/sonit/google_client_secret.json` (or `/etc/sonit/google_client_secret.json`). End users just launch `hybrid-ui` and press `g` to sign in with Google in their browser (`G` to sign out).
- **Manual / developer setup:** Place Desktop OAuth JSON at `~/.config/sonit/google_client_secret.json` (or set `SONIT_GOOGLE_CLIENT_ID` / `SONIT_GOOGLE_CLIENT_SECRET`), then press `g` inside `hybrid-ui` or run:

```bash
./build/hybrid/hybrid-ui --google-login
./build/hybrid/hybrid-ui
```

### Provider configuration

Auto-selection order (override with `SONIT_PROVIDER=auto|local|subsonic|navidrome|jellyfin|youtube_music`):

| Variable | Provider | Purpose |
| --- | --- | --- |
| `SONIT_PROVIDER` | All | `auto` (default), `youtube_music`/`ytmusic`, `subsonic`/`navidrome`, `jellyfin`, `local` |
| `SONIT_HTTP_TIMEOUT` | Remote | HTTP timeout in seconds (default `15`) |
| `SONIT_INSECURE_TLS` | Remote | Set to `1` to allow self-signed TLS certs |
| `SONIT_GOOGLE_CLIENT_ID`, `SONIT_GOOGLE_CLIENT_SECRET` | YT Music | Google Desktop OAuth credentials |
| `SONIT_GOOGLE_CLIENT_SECRETS` | YT Music | Path to OAuth JSON (falls back to `~/.config/sonit/`, `/etc/sonit/`, `/usr/share/sonit/`) |
| `SONIT_GOOGLE_TOKENS` | YT Music | Token store path (default `~/.config/sonit/google_tokens.json`, `0600`) |
| `SONIT_OPEN_CMD` | YT Music | Custom browser/PWA command for official handoff (default `xdg-open`) |
| `SONIT_MPRIS_PLAYER` | YT Music | Override `playerctl` MPRIS player name |
| `SONIT_SUBSONIC_URL` (or `SONIT_NAVIDROME_URL`) | Subsonic | Server base URL |
| `SONIT_SUBSONIC_USER` (or `SONIT_NAVIDROME_USER`) | Subsonic | Username |
| `SONIT_SUBSONIC_PASSWORD` (or `SONIT_NAVIDROME_PASSWORD`) | Subsonic | Password (sent as salted MD5 token) |
| `SONIT_SUBSONIC_TOKEN`, `SONIT_SUBSONIC_SALT` | Subsonic | Precomputed token/salt alternative |
| `SONIT_SUBSONIC_FORMAT`, `SONIT_SUBSONIC_BITRATE` | Subsonic | Optional transcode format and maxBitRate |
| `SONIT_JELLYFIN_URL` | Jellyfin | Server base URL |
| `SONIT_JELLYFIN_API_KEY` (or `SONIT_JELLYFIN_TOKEN`) | Jellyfin | API key or user access token |
| `SONIT_JELLYFIN_USER`, `SONIT_JELLYFIN_PASSWORD` | Jellyfin | Username/password auth (`AuthenticateByName`) |
| `SONIT_JELLYFIN_USER_ID` | Jellyfin | Optional explicit user ID (auto-discovered if omitted) |
| `SONIT_JELLYFIN_CONTAINER`, `SONIT_JELLYFIN_BITRATE` | Jellyfin | Optional universal audio transcoding |
| `SONIT_LIBRARY` | Local | Local audio directory (default `~/Music`) |

### Keys

| Key | Action |
| --- | --- |
| `/` | Focus search box |
| `Enter` (in search) | Run search |
| `Esc` | Leave search box |
| `Tab` | Cycle focus |
| `Up` / `Down` | Move through results |
| `Enter` (in results) | Play track (or open playlist / hand off to YT Music) |
| `l` | Load Liked Songs / full library |
| `p` | Browse playlists |
| `g` / `G` | Sign in with Google / sign out of Google |
| `Space` | Play / pause (`libmpv` or MPRIS) |
| `n` / `b` | Next / previous track (`libmpv` or MPRIS) |
| `q` | Quit (when search box is not focused) |
| `Ctrl+C` | Quit from anywhere |

## Smoke harnesses

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-smoke --query ""
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-player-smoke --query "" --ao null --speed 2
```
