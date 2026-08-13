#!/usr/bin/env python3
"""
Sky Radar - one-time Spotify authorisation helper.

The ESP32 has no browser, so it cannot complete Spotify's consent flow itself.
Run this once on a PC: it opens the consent page, captures the redirect, and
prints a refresh token to paste into src/config/secrets.h. The device then
exchanges that refresh token for short-lived access tokens on its own, forever
after - or at least for six months, which is how long Spotify keeps a refresh
token alive before requiring re-consent.

SETUP
  1. Go to https://developer.spotify.com/dashboard and create an app.
  2. In its settings, add this EXACT redirect URI:
         http://127.0.0.1:8888/callback
  3. Copy the Client ID and Client Secret.
  4. Run:
         python spotify_auth.py <client_id> <client_secret>

Requires only the Python standard library.
"""

import base64
import http.server
import json
import secrets
import sys
import threading
import time
import urllib.parse
import urllib.request
import webbrowser

REDIRECT_URI = "http://127.0.0.1:8888/callback"
PORT = 8888

# Every scope the firmware needs, requested in one consent screen. Adding a
# scope later means going through this whole flow again, so ask for the lot now.
SCOPES = " ".join([
    "user-read-playback-state",      # what is playing, on which device, volume
    "user-read-currently-playing",   # current track
    "user-modify-playback-state",    # play/pause/next/prev/seek/volume/shuffle
    "user-library-read",             # is this track liked?
    "user-library-modify",           # like / unlike
    "user-read-recently-played",     # history list
])

_result = {}


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path != "/callback":
            self.send_response(404)
            self.end_headers()
            return

        q = urllib.parse.parse_qs(parsed.query)
        _result["code"] = q.get("code", [None])[0]
        _result["state"] = q.get("state", [None])[0]
        _result["error"] = q.get("error", [None])[0]

        ok = _result["code"] is not None
        body = (
            "<html><body style='font-family:sans-serif;text-align:center;"
            "padding-top:60px'><h2>%s</h2><p>%s</p></body></html>"
            % (
                "Authorised" if ok else "Authorisation failed",
                "You can close this tab and return to the terminal."
                if ok else "Error: %s" % _result["error"],
            )
        ).encode()

        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass          # keep the terminal clean


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(1)

    client_id, client_secret = sys.argv[1], sys.argv[2]

    # CSRF guard: Spotify echoes this back and we check it matches.
    state = secrets.token_urlsafe(16)

    auth_url = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode({
        "client_id": client_id,
        "response_type": "code",
        "redirect_uri": REDIRECT_URI,
        "scope": SCOPES,
        "state": state,
        # Force the consent screen so re-running always yields a fresh token,
        # rather than silently reusing a previous grant.
        "show_dialog": "true",
    })

    server = http.server.HTTPServer(("127.0.0.1", PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()

    print("\nOpening your browser to authorise...")
    print("If it does not open, paste this into a browser:\n")
    print(auth_url + "\n")
    webbrowser.open(auth_url)

    print("Waiting for the redirect on %s ..." % REDIRECT_URI)
    # Sleep rather than spin - this can sit here for a while waiting on a human.
    waited = 0.0
    while "code" not in _result and "error" not in _result:
        time.sleep(0.2)
        waited += 0.2
        if waited > 300:
            print("\nTimed out after 5 minutes waiting for authorisation.")
            sys.exit(1)
    server.shutdown()

    if _result.get("error"):
        print("\nAuthorisation failed: %s" % _result["error"])
        sys.exit(1)
    if _result.get("state") != state:
        print("\nState mismatch - possible CSRF. Aborting.")
        sys.exit(1)

    # Exchange the one-time code for tokens.
    basic = base64.b64encode(
        ("%s:%s" % (client_id, client_secret)).encode()).decode()
    data = urllib.parse.urlencode({
        "grant_type": "authorization_code",
        "code": _result["code"],
        "redirect_uri": REDIRECT_URI,
    }).encode()

    req = urllib.request.Request(
        "https://accounts.spotify.com/api/token",
        data=data,
        headers={
            "Authorization": "Basic " + basic,
            "Content-Type": "application/x-www-form-urlencoded",
        },
    )
    with urllib.request.urlopen(req, timeout=20) as r:
        tok = json.load(r)

    refresh = tok.get("refresh_token")
    if not refresh:
        print("\nNo refresh_token in the response:\n%s" % json.dumps(tok, indent=2))
        sys.exit(1)

    print("\n" + "=" * 68)
    print("Paste these into src/config/secrets.h  (it is gitignored)")
    print("=" * 68)
    print('#define SPOTIFY_CLIENT_ID     "%s"' % client_id)
    print('#define SPOTIFY_CLIENT_SECRET "%s"' % client_secret)
    print('#define SPOTIFY_REFRESH_TOKEN "%s"' % refresh)
    print("=" * 68)
    print("\nTreat the refresh token like a password - it grants ongoing")
    print("access to your account. Spotify expires it after ~6 months, at")
    print("which point run this script again.\n")


if __name__ == "__main__":
    main()
