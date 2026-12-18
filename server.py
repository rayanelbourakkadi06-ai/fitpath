#!/usr/bin/env python3
"""
server.py - small web front end for fitpath (Python standard library only).

Routes
    GET  /              the wizard page (index.html)
    GET  /healthz       {"status": "ok"} - for scripts and Kubernetes probes
    POST /api/project   JSON profile in, JSON projection out

How fitpath is run (chosen by environment variables)
    FITPATH_BIN set     run that binary directly - used inside a Kubernetes
                        pod, where there is no Docker to call
    otherwise           docker run --rm $FITPATH_IMAGE ...  (default fitpath:1.0)

Other settings: HOST (default 127.0.0.1), PORT (default 8080),
FITPATH_TIMEOUT seconds (default 20).

Security notes
    * fitpath is started with an argument LIST, never a shell string, so a
      value like "m; rm -rf /" reaches fitpath as plain text and is rejected
      there. No shell ever sees it.
    * Only the seven known keys are forwarded; anything else is refused
      before fitpath runs.
"""

import json
import os
import re
import subprocess
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

IMAGE = os.environ.get("FITPATH_IMAGE", "fitpath:1.0")
BINARY = os.environ.get("FITPATH_BIN", "")
TIMEOUT = float(os.environ.get("FITPATH_TIMEOUT", "20"))
HOST = os.environ.get("HOST", "127.0.0.1")
PORT = int(os.environ.get("PORT", "8080"))

PAGE = Path(__file__).with_name("index.html")
KEYS = ("sex", "age", "height", "weight", "goal", "activity", "pace")
MAX_BODY = 4096          # a real profile is ~150 bytes; refuse anything huge
MAX_VALUE_LENGTH = 20    # longest legal value is "sedentary" (9 chars)

# One table row printed by fitpath.c, e.g.
#    3    88.50   1895   2937    2387   -0.50  F
ROW = re.compile(
    r"^\s*(\d+)\s+([\d.]+)\s+(\d+)\s+(\d+)\s+(\d+)\s+([+-][\d.]+)(\s+F)?\s*$"
)

# Exit codes from fitpath_core.h, grouped by their first digit.
INPUT_ERRORS = {10, 11, 12, 13, 20, 21, 22, 30}
NOT_REACHED = 31


def fitpath_command(args):
    """Build the argument list. Never a string - see the security notes."""
    if BINARY:
        return [BINARY, *args]
    return ["docker", "run", "--rm", IMAGE, *args]


def parse_output(text):
    """Turn fitpath's printed table into JSON-friendly data.

    Parsing text couples us to the output format, but it keeps fitpath a
    plain command-line program. test-web.sh catches it if the format ever
    changes.
    """
    weeks, result, hint = [], "", ""
    for line in text.splitlines():
        match = ROW.match(line)
        if match:
            number, weight, bmr, burn, target, change, floor = match.groups()
            weeks.append({
                "week": int(number),
                "weight": float(weight),
                "bmr": int(bmr),
                "burn": int(burn),
                "target": int(target),
                "change": float(change),
                "floor": floor is not None,
            })
        elif line.startswith("result: "):
            result = line[len("result: "):]
        elif line.startswith("hint: "):
            hint = line[len("hint: "):]
    return weeks, result, hint


def run_projection(profile):
    """Validate the request shape, run fitpath, map its exit code to HTTP.

    Returns (http_status, json_body).
    """
    if not isinstance(profile, dict):
        return HTTPStatus.BAD_REQUEST, {"ok": False, "error": "body must be a JSON object"}

    unknown = sorted(set(profile) - set(KEYS))
    if unknown:
        return HTTPStatus.BAD_REQUEST, {"ok": False, "error": f"unknown field: {unknown[0]}"}

    args = []
    for key in KEYS:
        if key not in profile:
            continue  # fitpath itself reports the missing key (exit 10)
        value = str(profile[key]).strip()
        if len(value) > MAX_VALUE_LENGTH:
            return HTTPStatus.BAD_REQUEST, {"ok": False, "error": f"{key}: value too long"}
        args.append(f"{key}={value}")

    try:
        done = subprocess.run(
            fitpath_command(args),
            capture_output=True, text=True, timeout=TIMEOUT, check=False,
        )
    except subprocess.TimeoutExpired:
        return HTTPStatus.GATEWAY_TIMEOUT, {
            "ok": False, "error": f"fitpath did not answer within {TIMEOUT:g} s"}
    except FileNotFoundError:
        missing = BINARY or "docker"
        return HTTPStatus.INTERNAL_SERVER_ERROR, {
            "ok": False, "error": f"cannot start fitpath: '{missing}' not found"}

    code = done.returncode
    if code in INPUT_ERRORS:
        # fitpath prints "error: <reason>" on stderr; pass the reason on.
        first_line = (done.stderr.strip().splitlines() or ["invalid input"])[0]
        return HTTPStatus.BAD_REQUEST, {
            "ok": False, "exit_code": code,
            "error": first_line.removeprefix("error: ")}

    if code not in (0, NOT_REACHED):
        # Anything else (125 = docker couldn't start the image, crashes...)
        # is our fault, not the user's.
        return HTTPStatus.INTERNAL_SERVER_ERROR, {
            "ok": False, "exit_code": code,
            "error": "fitpath failed to run", "detail": done.stderr.strip()[-300:]}

    weeks, result, hint = parse_output(done.stdout)
    return HTTPStatus.OK, {
        "ok": True,
        "exit_code": code,
        "reached": code == 0,
        "goal": float(profile["goal"]),
        "start": float(profile["weight"]),
        "weeks": weeks,
        "result": result,
        "hint": hint,
    }


class Handler(BaseHTTPRequestHandler):
    server_version = "fitpath-web"

    def send_json(self, status, body):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            data = PAGE.read_bytes()
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        elif self.path == "/healthz":
            self.send_json(HTTPStatus.OK, {"status": "ok"})
        elif self.path == "/api/project":
            self.send_json(HTTPStatus.METHOD_NOT_ALLOWED, {"ok": False, "error": "use POST"})
        else:
            self.send_json(HTTPStatus.NOT_FOUND, {"ok": False, "error": "not found"})

    def do_POST(self):
        if self.path != "/api/project":
            self.send_json(HTTPStatus.NOT_FOUND, {"ok": False, "error": "not found"})
            return

        length = int(self.headers.get("Content-Length") or 0)
        if length > MAX_BODY:
            self.send_json(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, {"ok": False, "error": "body too large"})
            return
        try:
            profile = json.loads(self.rfile.read(length) or b"null")
        except (json.JSONDecodeError, UnicodeDecodeError):
            self.send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "body is not valid JSON"})
            return

        status, body = run_projection(profile)
        self.send_json(status, body)

    def log_message(self, fmt, *args):
        # One short line per request instead of the default noisy format.
        print(f"{self.command} {self.path} -> {args[1] if len(args) > 1 else ''}", flush=True)


def main():
    mode = f"binary {BINARY}" if BINARY else f"docker image {IMAGE}"
    print(f"fitpath web on http://{HOST}:{PORT} (using {mode})", flush=True)
    ThreadingHTTPServer((HOST, PORT), Handler).serve_forever()


if __name__ == "__main__":
    main()
