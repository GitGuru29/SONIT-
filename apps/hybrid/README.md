# SONIT standalone player (`apps/hybrid`)

`hybrid-ui` is a self-contained C++20 terminal music player built on `libmpv`,
`libcurl`, OpenSSL, `nlohmann_json`, and FTXUI. All provider logic, OAuth flows,
and playback run in-process inside one native binary. It builds separately from
the root `CMakeLists.txt` so it does not touch the custom `sonit` terminal
runtime or its test suite.

## Files

| Path | Purpose |
| --- | --- |
| `CMakeLists.txt` | Build configuration (`libmpv`, `libcurl`, OpenSSL, `nlohmann_json`, FTXUI) |
| `src/providers/common.*` | Shared data types, URL encoding and redaction, ID validation, XDG/system paths |
| `src/providers/crypto.*` | OpenSSL 3 random bytes, salted MD5 tokens, SHA-256 PKCE (`S256`) |
| `src/providers/http_client.*` | Cancellable `libcurl` HTTP/HTTPS wrapper |
| `src/providers/local_provider.*` | Recursive local audio scanner (`SONIT_LIBRARY`, default `~/Music`) |
| `src/providers/subsonic_provider.*` | Subsonic / OpenSubsonic v1.16.1 client (Navidrome, Gonic, Airsonic) |
| `src/providers/jellyfin_provider.*` | Jellyfin client (API key or `AuthenticateByName`) |
| `src/providers/google_auth.*` | Loopback Google OAuth 2.0 PKCE flow, `0600` token file, automatic refresh |
| `src/providers/youtube_music_provider.*` | YouTube Data API v3 client for Liked Songs, playlists, and music search |
| `src/providers/mpris.*` | Browser/PWA launch handoff and Linux MPRIS control via `playerctl` |
| `src/providers/provider_service.*` | Thread-safe provider facade with live sign-in/sign-out reload |
| `src/player.*` | `libmpv` event loop, async track loader, queue, EOF advance, 75% pre-fetch |
| `src/ui.*`, `src/ui_main.cpp` | FTXUI interface and CLI entry point (`hybrid-ui`) |
| `src/main.cpp` | Headless provider CLI and native self-tests (`hybrid-smoke`) |
| `src/player_smoke.cpp` | Headless `libmpv` playback harness (`hybrid-player-smoke`) |
| `tests/*.py` | Mock HTTP/OAuth server and PTY integration tests run by CTest |

## Build

Requirements: CMake 3.20+, a C++20 compiler, `pkg-config`, `libmpv`, `libcurl`,
and OpenSSL. Python 3 is optional and only used to run the mock-server and PTY
integration tests under `ctest`.

```bash
cmake -S apps/hybrid -B build/hybrid
cmake --build build/hybrid -j
ctest --test-dir build/hybrid --output-on-failure
```

Pass `-DHYBRID_BUILD_UI=OFF` at configure time if you only want the headless
`hybrid-smoke` and `hybrid-player-smoke` binaries without fetching FTXUI.

## Run

### Local library

If no remote server or Google session is active, `hybrid-ui` scans `~/Music` (or
`SONIT_LIBRARY`):

```bash
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-ui
```

### Navidrome / OpenSubsonic / Subsonic

```bash
SONIT_SUBSONIC_URL="https://music.example.com" \
SONIT_SUBSONIC_USER="alice" \
SONIT_SUBSONIC_PASSWORD="your-password" \
./build/hybrid/hybrid-ui
```

### Jellyfin

```bash
SONIT_JELLYFIN_URL="https://jellyfin.example.com" \
SONIT_JELLYFIN_API_KEY="your-api-key" \
./build/hybrid/hybrid-ui
```

Username and password login (`SONIT_JELLYFIN_USER` and
`SONIT_JELLYFIN_PASSWORD`) is also supported when you do not want to issue an
API key.

### Google / YouTube Music companion

To stay within YouTube API terms, `hybrid-ui` uses the official YouTube Data API
v3 to browse your Liked Songs, playlists, and search catalog, hands selected
tracks off to the official YouTube Music web player or PWA, and controls
transport and progress over Linux MPRIS (`playerctl`).

1. Supply a Google Cloud **Desktop App** OAuth client JSON (with YouTube Data
   API v3 enabled) in one of:
   - `~/.config/sonit/google_client_secret.json` for single-user setups
   - `/etc/sonit/google_client_secret.json` or `/usr/share/sonit/google_client_secret.json` for system/distro packages (such as ArchTitan OS)
   - `SONIT_GOOGLE_CLIENT_ID` and `SONIT_GOOGLE_CLIENT_SECRET` in the environment
2. Launch `./build/hybrid/hybrid-ui` and press `g` to sign in through your
   browser (`G` signs out), or manage credentials from the shell:

```bash
./build/hybrid/hybrid-ui --google-login
./build/hybrid/hybrid-ui --google-status
./build/hybrid/hybrid-ui --google-logout
```

Tokens are written with `0600` permissions to
`~/.config/sonit/google_tokens.json` (override with `SONIT_GOOGLE_TOKENS`).

### Command-line options

```text
hybrid-ui [--ao DRIVER] [--speed FACTOR]
hybrid-ui --google-login [--client-secrets PATH] [--no-browser]
hybrid-ui --google-status | --google-logout
```

- `--ao DRIVER` — `libmpv` audio output driver (default `auto`; `null` for headless runs)
- `--speed FACTOR` — playback speed multiplier (default `1.0`)
- `--google-login` — run interactive browser OAuth 2.0 PKCE login and exit
- `--client-secrets PATH` — explicit path to a Google Desktop OAuth JSON file
- `--no-browser` — print the authorization URL instead of launching a browser
- `--google-status` — print the active Google account and token expiry
- `--google-logout` — delete stored OAuth tokens

## Provider configuration

When `SONIT_PROVIDER` is unset or `auto`, `hybrid-ui` picks the first match in
this order:

1. **Subsonic** if `SONIT_SUBSONIC_URL` or `SONIT_NAVIDROME_URL` is set
2. **Jellyfin** if `SONIT_JELLYFIN_URL` is set
3. **YouTube Music** if a Google token file exists and `SONIT_LIBRARY` is unset (or `SONIT_GOOGLE_TOKENS` points to an existing token file)
4. **Local** (`SONIT_LIBRARY`, falling back to `~/Music`)

| Variable | Provider | Purpose |
| --- | --- | --- |
| `SONIT_PROVIDER` | All | Force `auto`, `local`, `subsonic` (`navidrome`), `jellyfin`, or `youtube_music` (`ytmusic`, `youtube`) |
| `SONIT_HTTP_TIMEOUT` | Remote | HTTP request timeout in seconds (default `15`) |
| `SONIT_INSECURE_TLS` | Remote | Set to `1` to accept self-signed TLS certificates |
| `SONIT_LIBRARY` | Local | Local audio root directory (default `~/Music`) |
| `SONIT_SUBSONIC_URL`, `SONIT_NAVIDROME_URL` | Subsonic | Server base URL |
| `SONIT_SUBSONIC_USER`, `SONIT_NAVIDROME_USER` | Subsonic | Account username |
| `SONIT_SUBSONIC_PASSWORD`, `SONIT_NAVIDROME_PASSWORD` | Subsonic | Password (exchanged as a random-salt MD5 token) |
| `SONIT_SUBSONIC_TOKEN`, `SONIT_SUBSONIC_SALT` | Subsonic | Precomputed token and salt instead of a password |
| `SONIT_SUBSONIC_FORMAT`, `SONIT_SUBSONIC_BITRATE` | Subsonic | Optional stream format and `maxBitRate` |
| `SONIT_JELLYFIN_URL` | Jellyfin | Server base URL |
| `SONIT_JELLYFIN_API_KEY`, `SONIT_JELLYFIN_TOKEN` | Jellyfin | API key or user access token |
| `SONIT_JELLYFIN_USER`, `SONIT_JELLYFIN_PASSWORD` | Jellyfin | Username and password for `AuthenticateByName` |
| `SONIT_JELLYFIN_USER_ID` | Jellyfin | Explicit user ID (auto-discovered when omitted) |
| `SONIT_JELLYFIN_CONTAINER`, `SONIT_JELLYFIN_BITRATE` | Jellyfin | Optional universal audio container and bitrate |
| `SONIT_GOOGLE_CLIENT_ID`, `SONIT_GOOGLE_CLIENT_SECRET` | YT Music | Google Desktop OAuth client credentials |
| `SONIT_GOOGLE_CLIENT_SECRETS` | YT Music | Path to OAuth client JSON |
| `SONIT_GOOGLE_TOKENS` | YT Music | Token file path (default `~/.config/sonit/google_tokens.json`) |
| `SONIT_OPEN_CMD` | YT Music | Command used to open track URLs (default `xdg-open`) |
| `SONIT_MPRIS_PLAYER` | YT Music | Specific `playerctl` player name to target |

## Keys

| Key | Action |
| --- | --- |
| `/` | Focus the search box |
| `Enter` (in search) | Run search |
| `Esc` | Leave the search box |
| `Tab` | Cycle pane focus |
| `Up` / `Down` | Move selection |
| `Enter` (in list) | Play track and queue remaining items, open playlist, or hand off to YouTube Music |
| `l` | Load Liked Songs (YouTube Music) or full library |
| `p` | List playlists |
| `g` / `G` | Sign in to Google / sign out of Google |
| `Space` | Play or pause (`libmpv` or MPRIS) |
| `n` / `b` | Next or previous track (`libmpv` or MPRIS) |
| `q` | Quit (when search is not focused) |
| `Ctrl+C` | Quit immediately |

## Smoke harnesses

```bash
./build/hybrid/hybrid-smoke --self-test
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-smoke --query ""
SONIT_LIBRARY="$HOME/Music" ./build/hybrid/hybrid-player-smoke --query "" --ao null --speed 2
```
