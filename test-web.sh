#!/usr/bin/env bash
#
# test-web.sh - integration checks for server.py.
#
# test.sh checks the container on its own. This script checks the whole
# chain a browser uses:  HTTP request -> server.py -> fitpath -> JSON.
#
# usage:  ./test-web.sh [image] [port]     defaults: fitpath:1.0 8099
#
# Starts its own server on a spare port and always stops it again, even
# if a check fails (see the trap below). Needs curl and python3.

set -u

IMAGE="${1:-fitpath:1.0}"
PORT="${2:-8099}"
URL="http://127.0.0.1:$PORT"
LOG_DIR="results"
LOG_FILE="$LOG_DIR/test-web.log"
SERVER_LOG="$LOG_DIR/server.log"

passed=0
failed=0
mkdir -p "$LOG_DIR"
: > "$LOG_FILE"

pass() { passed=$((passed + 1)); printf '  PASS  %s\n' "$1"; echo "PASS  $1" >> "$LOG_FILE"; }
fail() { failed=$((failed + 1)); printf '  FAIL  %s\n        %s\n' "$1" "$2"; echo "FAIL  $1 -- $2" >> "$LOG_FILE"; }

# ---------------------------------------------------------------------
# start the server, and make sure it is stopped however the script ends

FITPATH_IMAGE="$IMAGE" PORT="$PORT" python3 server.py > "$SERVER_LOG" 2>&1 &
SERVER_PID=$!
trap 'kill "$SERVER_PID" 2>/dev/null' EXIT

# Wait up to 10 s for /healthz instead of a fixed sleep: fast machines
# don't wait for nothing, slow CI runners don't fail at random.
for _ in $(seq 1 50); do
    curl -fs "$URL/healthz" > /dev/null 2>&1 && break
    sleep 0.2
done
if ! curl -fs "$URL/healthz" > /dev/null 2>&1; then
    echo "test-web.sh: server did not start - see $SERVER_LOG"
    exit 2
fi

echo "fitpath web tests on $URL (image $IMAGE)"
echo

# ---------------------------------------------------------------------
# helpers

# request <method> <path> [json body]  ->  sets $CODE and $BODY
request() {
    local method=$1 path=$2 data=${3:-}
    local reply
    if [ -n "$data" ]; then
        reply=$(curl -s -w '\n%{http_code}' -X "$method" \
                -H 'Content-Type: application/json' --data "$data" "$URL$path")
    else
        reply=$(curl -s -w '\n%{http_code}' -X "$method" "$URL$path")
    fi
    CODE=${reply##*$'\n'}
    BODY=${reply%$'\n'*}
    printf '%s %s %s\n-> %s %s\n\n' "$method" "$path" "$data" "$CODE" "$BODY" >> "$LOG_FILE"
}

# json_is <python expression about `d`>: true if it holds for $BODY.
# Example: json_is 'd["reached"] is True'
json_is() {
    printf '%s' "$BODY" | python3 -c "
import json, sys
d = json.load(sys.stdin)
sys.exit(0 if ($1) else 1)" 2>/dev/null
}

# expect <description> <http code> <python condition on d>
expect() {
    if [ "$CODE" != "$2" ]; then
        fail "$1" "expected HTTP $2, got $CODE: $BODY"
    elif ! json_is "$3"; then
        fail "$1" "JSON check failed ($3): $BODY"
    else
        pass "$1"
    fi
}

profile() {  # profile <goal> <activity> <pace>  -> JSON for a fixed person
    printf '{"sex":"m","age":"25","height":"180","weight":"90","goal":"%s","activity":"%s","pace":"%s"}' "$1" "$2" "$3"
}

# ---------------------------------------------------------------------
echo "pages"

request GET /
if [ "$CODE" = 200 ] && printf '%s' "$BODY" | grep -q 'id="wizard"'; then
    pass "GET / serves the wizard page"
else
    fail "GET / serves the wizard page" "HTTP $CODE"
fi

request GET /healthz
expect "GET /healthz reports ok" 200 'd == {"status": "ok"}'

request GET /no-such-page
expect "unknown path -> 404" 404 'd["ok"] is False'

request GET /api/project
expect "GET on the API -> 405 (POST only)" 405 'd["ok"] is False'

# ---------------------------------------------------------------------
echo
echo "projections"

request POST /api/project "$(profile 85 moderate normal)"
expect "valid cut -> 10 weeks, same numbers as the CLI" 200 \
  'd["reached"] and len(d["weeks"]) == 10 and d["weeks"][0] == {"week": 1, "weight": 89.5, "bmr": 1905, "burn": 2953, "target": 2403, "change": -0.5, "floor": False}'

request POST /api/project \
  '{"sex":"f","age":"30","height":"160","weight":"50","goal":"49","activity":"sedentary","pace":"fast"}'
expect "floor weeks are flagged in JSON" 200 \
  'd["weeks"][0]["floor"] is True and d["weeks"][-1]["floor"] is False'

request POST /api/project \
  '{"sex":"f","age":"40","height":"160","weight":"90","goal":"50","activity":"sedentary","pace":"slow"}'
expect "a year is not enough -> 200 with reached=false and a hint" 200 \
  'd["reached"] is False and d["exit_code"] == 31 and len(d["weeks"]) == 52 and d["hint"]'

# ---------------------------------------------------------------------
echo
echo "bad requests"

request POST /api/project "$(profile 85 couch normal)"
expect "unknown activity -> 400 with fitpath's own message" 400 \
  'd["exit_code"] == 22 and "couch" in d["error"]'

request POST /api/project '{"sex":"m","age":"25"}'
expect "missing fields -> 400 (exit 10)" 400 'd["exit_code"] == 10'

request POST /api/project "$(profile 90 moderate normal)"
expect "goal equals weight -> 400 (exit 30)" 400 'd["exit_code"] == 30'

request POST /api/project '{"sex":"m", "mood":"happy"}'
expect "extra field is refused before fitpath runs" 400 '"mood" in d["error"]'

request POST /api/project 'this is not json'
expect "broken JSON -> 400" 400 '"JSON" in d["error"]'

# The value tries to sneak in a shell command. Because server.py passes an
# argument LIST (no shell), it reaches fitpath as plain text and fails
# validation; the marker file must never appear.
rm -f /tmp/fpx
request POST /api/project \
  '{"sex":"m;touch /tmp/fpx","age":"25","height":"180","weight":"90","goal":"85","activity":"moderate","pace":"normal"}'
if [ "$CODE" = 400 ] && [ ! -e /tmp/fpx ]; then
    pass "shell injection attempt is harmless"
else
    fail "shell injection attempt is harmless" "HTTP $CODE, marker exists: $([ -e /tmp/fpx ] && echo yes || echo no)"
fi

# ---------------------------------------------------------------------
total=$((passed + failed))
echo
echo "test-web.sh: $passed/$total checks passed (log: $LOG_FILE)"
[ "$failed" -eq 0 ]
