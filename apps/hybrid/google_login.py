#!/usr/bin/env python3
"""Google OAuth 2.0 sign-in helper for SONIT.

Usage:
  python3 apps/hybrid/google_login.py login [--client-secrets PATH] [--no-browser]
  python3 apps/hybrid/google_login.py status
  python3 apps/hybrid/google_login.py logout

Stores auto-refreshing OAuth tokens at ~/.config/sonit/google_tokens.json (0600).
Requires a Desktop App OAuth client from Google Cloud Console with the YouTube
Data API v3 enabled, provided either via:
  - ~/.config/sonit/google_client_secret.json (or --client-secrets PATH)
  - SONIT_GOOGLE_CLIENT_ID (+ optional SONIT_GOOGLE_CLIENT_SECRET)
"""

from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

_HERE = str(Path(__file__).resolve().parent)
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

from providers.google_auth import GoogleAuthManager  # noqa: E402


def cmd_login(args: argparse.Namespace) -> int:
    secrets_path = Path(args.client_secrets).expanduser() if args.client_secrets else None
    manager = GoogleAuthManager(client_secrets_path=secrets_path)

    def announce(url: str) -> None:
        print("Open this URL in your browser to sign in with Google:\n")
        print(f"  {url}\n")
        print("Waiting for OAuth callback on 127.0.0.1...")

    result = manager.login_interactive(
        open_browser=not args.no_browser,
        timeout_seconds=args.timeout,
        on_auth_url=announce,
    )
    who = result.get("email") or result.get("name") or "Google account"
    print(f"\nSigned in as {who}.")
    print(f"Tokens saved (0600) to {result['token_path']}")
    return 0


def cmd_status(_args: argparse.Namespace) -> int:
    manager = GoogleAuthManager()
    if not manager.has_tokens():
        print("Not signed in to Google.")
        print(f"Expected token file: {manager.token_path}")
        return 1
    info = manager.account_info()
    who = info.get("email") or info.get("name") or "(unknown account)"
    remaining = int(max(0.0, info.get("expires_at", 0.0) - time.time()))
    print(f"Signed in as: {who}")
    print(f"Token file:   {manager.token_path}")
    print(f"Expires in:   {remaining}s (refresh_token={'yes' if info.get('has_refresh_token') else 'no'})")
    return 0


def cmd_logout(_args: argparse.Namespace) -> int:
    manager = GoogleAuthManager()
    if manager.logout():
        print(f"Removed stored Google tokens ({manager.token_path}).")
    else:
        print("Already signed out.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        prog="google_login.py",
        description="Manage Google OAuth 2.0 sign-in for SONIT YouTube Music companion mode.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_login = sub.add_parser("login", help="Sign in with Google via local browser OAuth")
    p_login.add_argument(
        "--client-secrets",
        help="Path to Google Cloud Desktop App client_secret_*.json",
    )
    p_login.add_argument(
        "--no-browser",
        action="store_true",
        help="Print the authorization URL instead of launching a browser automatically",
    )
    p_login.add_argument(
        "--timeout",
        type=float,
        default=180.0,
        help="Seconds to wait for the OAuth redirect callback (default: 180)",
    )
    p_login.set_defaults(func=cmd_login)

    p_status = sub.add_parser("status", help="Show current Google sign-in status")
    p_status.set_defaults(func=cmd_status)

    p_logout = sub.add_parser("logout", help="Delete stored Google OAuth tokens")
    p_logout.set_defaults(func=cmd_logout)

    args = parser.parse_args()
    try:
        return args.func(args)
    except Exception as error:  # noqa: BLE001
        print(f"sonit-google-login: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

