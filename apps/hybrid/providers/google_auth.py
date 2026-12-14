"""Official Google OAuth 2.0 (Installed App PKCE) authentication and token store.

Uses only the Python standard library. Tokens are persisted with 0600 file
permissions under ~/.config/sonit/google_tokens.json (or SONIT_GOOGLE_TOKENS)
and refreshed automatically before expiry.
"""

from __future__ import annotations

import base64
import hashlib
import html
import json
import os
import secrets
import shlex
import shutil
import stat
import subprocess
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import webbrowser
from collections.abc import Mapping
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from .base import build_ssl_context, parse_timeout, redact_url

DEFAULT_AUTH_URL = "https://accounts.google.com/o/oauth2/v2/auth"
DEFAULT_TOKEN_URL = "https://oauth2.googleapis.com/token"
DEFAULT_USERINFO_URL = "https://www.googleapis.com/oauth2/v2/userinfo"
DEFAULT_SYSTEM_CONFIG_DIRS = ("/etc/sonit", "/usr/share/sonit")

YOUTUBE_SCOPES = (
    "https://www.googleapis.com/auth/youtube.readonly",
    "https://www.googleapis.com/auth/userinfo.email",
    "https://www.googleapis.com/auth/userinfo.profile",
)


def default_config_dir(env: Mapping[str, str] | None = None) -> Path:
    source = os.environ if env is None else env
    xdg = source.get("XDG_CONFIG_HOME", "").strip()
    if xdg:
        return Path(xdg).expanduser() / "sonit"
    return Path.home() / ".config" / "sonit"


def default_token_path(env: Mapping[str, str] | None = None) -> Path:
    source = os.environ if env is None else env
    configured = source.get("SONIT_GOOGLE_TOKENS", "").strip()
    if configured:
        return Path(configured).expanduser()
    return default_config_dir(source) / "google_tokens.json"


def default_client_secrets_path(env: Mapping[str, str] | None = None) -> Path:
    source = os.environ if env is None else env
    configured = source.get("SONIT_GOOGLE_CLIENT_SECRETS", "").strip()
    if configured:
        return Path(configured).expanduser()
    return default_config_dir(source) / "google_client_secret.json"


def generate_pkce_pair() -> tuple[str, str]:
    """Return (code_verifier, code_challenge) using PKCE S256."""
    verifier = secrets.token_urlsafe(64)
    digest = hashlib.sha256(verifier.encode("ascii")).digest()
    challenge = base64.urlsafe_b64encode(digest).rstrip(b"=").decode("ascii")
    return verifier, challenge


def _write_secure_json(path: Path, payload: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.chmod(path.parent, stat.S_IRWXU)
    except OSError:
        pass

    tmp_path = path.with_suffix(path.suffix + f".tmp.{os.getpid()}")
    flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC
    fd = os.open(tmp_path, flags, 0o600)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            json.dump(payload, handle, indent=2)
            handle.write("\n")
        os.chmod(tmp_path, 0o600)
        os.replace(tmp_path, path)
    except Exception:
        try:
            tmp_path.unlink(missing_ok=True)
        except OSError:
            pass
        raise


def system_client_secrets_paths(
    env: Mapping[str, str] | None = None,
) -> list[Path]:
    """Return system-wide OAuth client JSON locations (for OS packaging)."""
    source = os.environ if env is None else env
    raw = source.get("SONIT_SYSTEM_CONFIG_DIRS", "").strip()
    dirs = (
        [entry.strip() for entry in raw.split(":") if entry.strip()]
        if raw
        else list(DEFAULT_SYSTEM_CONFIG_DIRS)
    )
    return [Path(directory) / "google_client_secret.json" for directory in dirs]


def _open_oauth_url(url: str, env: Mapping[str, str]) -> None:
    """Launch the user's browser detached with stdio silenced (safe inside sidecar)."""
    custom = (
        env.get("SONIT_OAUTH_OPEN_CMD", "").strip()
        or env.get("SONIT_OPEN_CMD", "").strip()
    )
    if custom:
        command = [*shlex.split(custom), url]
    else:
        opener = shutil.which("xdg-open", path=env.get("PATH"))
        if not opener:
            webbrowser.open(url)
            return
        command = [opener, url]

    subprocess.Popen(
        command,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
        env=dict(env),
    )


def load_client_config(
    env: Mapping[str, str] | None = None,
    client_secrets_path: Path | None = None,
) -> tuple[str, str]:
    """Load (client_id, client_secret) from env vars, user config, or OS package paths.

    Lookup order:
      1. SONIT_GOOGLE_CLIENT_ID (+ optional SONIT_GOOGLE_CLIENT_SECRET)
      2. Explicit client_secrets_path or SONIT_GOOGLE_CLIENT_SECRETS
      3. User config (~/.config/sonit/google_client_secret.json)
      4. System-wide OS package config (/etc/sonit/google_client_secret.json,
         /usr/share/sonit/google_client_secret.json)
    """
    source = os.environ if env is None else env

    env_id = source.get("SONIT_GOOGLE_CLIENT_ID", "").strip()
    env_secret = source.get("SONIT_GOOGLE_CLIENT_SECRET", "").strip()
    if env_id:
        return env_id, env_secret

    candidates: list[Path] = []
    if client_secrets_path is not None:
        candidates.append(client_secrets_path)
    else:
        candidates.append(default_client_secrets_path(source))
        candidates.extend(system_client_secrets_paths(source))

    for secrets_file in candidates:
        if not secrets_file.is_file():
            continue
        try:
            raw = json.loads(secrets_file.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise ValueError(
                f"failed to read Google client secrets {secrets_file}: {error}"
            ) from None

        section = raw.get("installed") or raw.get("web") or raw
        if isinstance(section, dict):
            client_id = str(section.get("client_id", "")).strip()
            client_secret = str(section.get("client_secret", "")).strip()
            if client_id:
                return client_id, client_secret

    searched = ", ".join(str(path) for path in candidates)
    raise ValueError(
        "Google OAuth client credentials not found; set SONIT_GOOGLE_CLIENT_ID "
        f"or place Desktop OAuth JSON at one of: {searched}"
    )


class GoogleAuthManager:
    """Manages Google OAuth 2.0 tokens with automatic refresh."""

    def __init__(
        self,
        env: Mapping[str, str] | None = None,
        token_path: Path | None = None,
        client_secrets_path: Path | None = None,
    ) -> None:
        self._env = dict(os.environ if env is None else env)
        self.token_path = (
            token_path if token_path is not None else default_token_path(self._env)
        )
        self._client_secrets_path = client_secrets_path
        self.auth_url = (
            self._env.get("SONIT_GOOGLE_AUTH_URL", "").strip() or DEFAULT_AUTH_URL
        )
        self.token_url = (
            self._env.get("SONIT_GOOGLE_TOKEN_URL", "").strip() or DEFAULT_TOKEN_URL
        )
        self.userinfo_url = (
            self._env.get("SONIT_GOOGLE_USERINFO_URL", "").strip()
            or DEFAULT_USERINFO_URL
        )
        self.timeout = parse_timeout(self._env)
        self._ssl_context = build_ssl_context(self._env)
        self._lock = threading.Lock()
        self._tokens: dict | None = None

    def has_tokens(self) -> bool:
        return self.token_path.is_file()

    def load_tokens(self) -> dict:
        if not self.token_path.is_file():
            raise RuntimeError(
                "not signed in to Google; run: python3 apps/hybrid/google_login.py login"
            )
        try:
            data = json.loads(self.token_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise RuntimeError(f"failed to read Google tokens: {error}") from None
        if not isinstance(data, dict) or not data.get("access_token"):
            raise RuntimeError(
                "invalid Google token file; run: python3 apps/hybrid/google_login.py login"
            )
        return data

    def account_info(self) -> dict:
        with self._lock:
            if self._tokens is None and self.token_path.is_file():
                try:
                    self._tokens = self.load_tokens()
                except RuntimeError:
                    return {}
            tokens = self._tokens or {}
            return {
                "email": str(tokens.get("email", "")),
                "name": str(tokens.get("name", "")),
                "expires_at": float(tokens.get("expires_at", 0.0)),
                "has_refresh_token": bool(tokens.get("refresh_token")),
            }

    def _post_token(self, form_data: dict[str, str]) -> dict:
        encoded = urllib.parse.urlencode(form_data).encode("utf-8")
        request = urllib.request.Request(
            self.token_url,
            data=encoded,
            headers={
                "Content-Type": "application/x-www-form-urlencoded",
                "Accept": "application/json",
                "User-Agent": "SONIT/0.1",
            },
            method="POST",
        )
        try:
            with urllib.request.urlopen(
                request, timeout=self.timeout, context=self._ssl_context
            ) as response:
                body = response.read().decode("utf-8")
        except urllib.error.HTTPError as error:
            detail = ""
            try:
                err_json = json.loads(error.read().decode("utf-8"))
                detail = str(
                    err_json.get("error_description") or err_json.get("error") or ""
                )
            except Exception:
                pass
            suffix = f": {detail}" if detail else ""
            raise RuntimeError(
                f"Google OAuth token request failed (HTTP {error.code}{suffix})"
            ) from None
        except urllib.error.URLError as error:
            raise RuntimeError(
                f"Google OAuth connection error: {redact_url(str(error.reason))}"
            ) from None

        try:
            payload = json.loads(body)
        except json.JSONDecodeError as error:
            raise RuntimeError(f"Google OAuth returned invalid JSON: {error}") from None
        if not isinstance(payload, dict) or not payload.get("access_token"):
            raise RuntimeError("Google OAuth response did not include an access_token")
        return payload

    def _fetch_userinfo(self, access_token: str) -> dict:
        request = urllib.request.Request(
            self.userinfo_url,
            headers={
                "Authorization": f"Bearer {access_token}",
                "Accept": "application/json",
                "User-Agent": "SONIT/0.1",
            },
        )
        try:
            with urllib.request.urlopen(
                request, timeout=self.timeout, context=self._ssl_context
            ) as response:
                data = json.loads(response.read().decode("utf-8"))
                return data if isinstance(data, dict) else {}
        except Exception:
            return {}

    def _client_credentials_for_refresh(self, tokens: dict) -> tuple[str, str]:
        try:
            return load_client_config(self._env, self._client_secrets_path)
        except ValueError:
            client_id = str(tokens.get("client_id", "")).strip()
            client_secret = str(tokens.get("client_secret", "")).strip()
            if client_id:
                return client_id, client_secret
            raise

    def get_access_token(self, force_refresh: bool = False) -> str:
        with self._lock:
            if self._tokens is None:
                self._tokens = self.load_tokens()

            now = time.time()
            expires_at = float(self._tokens.get("expires_at", 0.0))
            if not force_refresh and expires_at > now + 60:
                return str(self._tokens["access_token"])

            refresh_token = str(self._tokens.get("refresh_token", "")).strip()
            if not refresh_token:
                if not force_refresh and expires_at > now:
                    return str(self._tokens["access_token"])
                raise RuntimeError(
                    "Google access token expired and no refresh_token is stored; "
                    "run: python3 apps/hybrid/google_login.py login"
                )

            client_id, client_secret = self._client_credentials_for_refresh(self._tokens)
            form = {
                "grant_type": "refresh_token",
                "refresh_token": refresh_token,
                "client_id": client_id,
            }
            if client_secret:
                form["client_secret"] = client_secret

            refreshed = self._post_token(form)
            expires_in = int(refreshed.get("expires_in", 3600))
            self._tokens["access_token"] = str(refreshed["access_token"])
            self._tokens["expires_at"] = now + expires_in
            if refreshed.get("refresh_token"):
                self._tokens["refresh_token"] = str(refreshed["refresh_token"])
            if refreshed.get("scope"):
                self._tokens["scope"] = str(refreshed["scope"])
            _write_secure_json(self.token_path, self._tokens)
            return str(self._tokens["access_token"])

    def login_interactive(
        self,
        *,
        open_browser: bool = True,
        timeout_seconds: float = 180.0,
        on_auth_url: object = None,
    ) -> dict:
        """Run interactive Desktop OAuth 2.0 PKCE login over loopback redirect."""
        client_id, client_secret = load_client_config(
            self._env, self._client_secrets_path
        )
        verifier, challenge = generate_pkce_pair()
        expected_state = secrets.token_urlsafe(24)

        result: dict[str, str] = {}
        received = threading.Event()

        class CallbackHandler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:
                return

            def do_GET(self) -> None:
                parsed = urllib.parse.urlsplit(self.path)
                if parsed.path != "/oauth2callback":
                    self.send_response(404)
                    self.end_headers()
                    return

                params = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
                state = (params.get("state") or [""])[0]
                error = (params.get("error") or [""])[0]
                code = (params.get("code") or [""])[0]

                if state != expected_state:
                    result["error"] = "OAuth state mismatch"
                    body = "<h2>SONIT Sign-In Failed</h2><p>State mismatch. Please retry.</p>"
                    status = 400
                elif error:
                    result["error"] = error
                    body = (
                        "<h2>SONIT Sign-In Cancelled</h2>"
                        f"<p>Google returned: {html.escape(error)}</p>"
                    )
                    status = 400
                elif not code:
                    result["error"] = "missing authorization code"
                    body = "<h2>SONIT Sign-In Failed</h2><p>Missing authorization code.</p>"
                    status = 400
                else:
                    result["code"] = code
                    body = (
                        "<h2>Signed in to SONIT</h2>"
                        "<p>Google authorization succeeded. You can close this tab and return to your terminal.</p>"
                    )
                    status = 200

                encoded_body = body.encode("utf-8")
                self.send_response(status)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(encoded_body)))
                self.end_headers()
                self.wfile.write(encoded_body)
                received.set()

        server = HTTPServer(("127.0.0.1", 0), CallbackHandler)
        port = server.server_address[1]
        redirect_uri = f"http://127.0.0.1:{port}/oauth2callback"

        auth_params = {
            "response_type": "code",
            "client_id": client_id,
            "redirect_uri": redirect_uri,
            "scope": " ".join(YOUTUBE_SCOPES),
            "access_type": "offline",
            "prompt": "consent",
            "code_challenge": challenge,
            "code_challenge_method": "S256",
            "state": expected_state,
        }
        authorize_url = f"{self.auth_url}?{urllib.parse.urlencode(auth_params)}"

        serve_thread = threading.Thread(
            target=lambda: server.handle_request(), daemon=True
        )
        serve_thread.start()

        try:
            if callable(on_auth_url):
                on_auth_url(authorize_url)
            if open_browser:
                _open_oauth_url(authorize_url, self._env)

            if not received.wait(timeout=timeout_seconds):
                raise RuntimeError("timed out waiting for Google sign-in callback")
        finally:
            server.server_close()

        if "error" in result:
            raise RuntimeError(f"Google sign-in failed: {result['error']}")

        form = {
            "grant_type": "authorization_code",
            "code": result["code"],
            "redirect_uri": redirect_uri,
            "client_id": client_id,
            "code_verifier": verifier,
        }
        if client_secret:
            form["client_secret"] = client_secret

        token_payload = self._post_token(form)
        now = time.time()
        expires_in = int(token_payload.get("expires_in", 3600))
        access_token = str(token_payload["access_token"])
        userinfo = self._fetch_userinfo(access_token)

        stored = {
            "access_token": access_token,
            "refresh_token": str(token_payload.get("refresh_token", "")),
            "token_type": str(token_payload.get("token_type", "Bearer")),
            "scope": str(token_payload.get("scope", " ".join(YOUTUBE_SCOPES))),
            "expires_at": now + expires_in,
            "client_id": client_id,
            "email": str(userinfo.get("email", "")),
            "name": str(userinfo.get("name", "")),
        }
        if client_secret:
            stored["client_secret"] = client_secret

        with self._lock:
            self._tokens = stored
            _write_secure_json(self.token_path, stored)

        return {
            "authenticated": True,
            "email": stored["email"],
            "name": stored["name"],
            "token_path": str(self.token_path),
        }

    def logout(self) -> bool:
        with self._lock:
            self._tokens = None
            if self.token_path.exists():
                self.token_path.unlink()
                return True
            return False

