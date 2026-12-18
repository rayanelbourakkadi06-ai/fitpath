#!/usr/bin/env bash
#
# test.sh - end-to-end checks of the fitpath Docker image.
#
# Unit tests (test_fitpath.c) check the functions one by one. This script
# checks the finished product the way a user sees it: run the container,
# then look at the printed text AND the exit code.
#
# usage:  ./test.sh [image]        default image: fitpath:1.0
# output: one line per check, a summary, and a full log in results/
#
# Written for bash 3.2 (the macOS default) so it runs the same on a Mac
# and in GitHub Actions.

set -u

IMAGE="${1:-fitpath:1.0}"
LOG_DIR="results"
LOG_FILE="$LOG_DIR/test-sh.log"

passed=0
failed=0

mkdir -p "$LOG_DIR"
: > "$LOG_FILE"

# A profile used by several checks. goal and pace are added per check,
# so a check can change them without creating a duplicate key.
# With goal=85 pace=normal the numbers were worked out by hand in
# Phase 1: week 1 = bmr 1905, burn 2953, target 2403, 10 weeks total.
BASE=(sex=m age=25 height=180 weight=90 activity=moderate)

# ---------------------------------------------------------------------
# helpers

log() { printf '%s\n' "$*" >> "$LOG_FILE"; }

pass() {
    passed=$((passed + 1))
    printf '  PASS  %s\n' "$1"
    log "PASS  $1"
}

fail() {
    failed=$((failed + 1))
    printf '  FAIL  %s\n        %s\n' "$1" "$2"
    log "FAIL  $1 -- $2"
}

# Runs the container. Afterwards $OUTPUT holds stdout+stderr and $STATUS
# holds the exit code. Both go into the log, so a CI failure can be
# understood from the uploaded log alone.
run_fitpath() {
    OUTPUT=$(docker run --rm "$IMAGE" "$@" 2>&1)
    STATUS=$?
    log "\$ fitpath $*"
    log "$OUTPUT"
    log "[exit $STATUS]"
    log ""
}

# check <description> <expected exit code> <text that must appear> <args...>
check() {
    local what=$1 want_status=$2 want_text=$3
    shift 3
    run_fitpath "$@"

    if [ "$STATUS" -ne "$want_status" ]; then
        fail "$what" "expected exit $want_status, got $STATUS"
    elif ! printf '%s\n' "$OUTPUT" | grep -qF -- "$want_text"; then
        fail "$what" "output did not contain: $want_text"
    else
        pass "$what"
    fi
}

# ---------------------------------------------------------------------
# preflight: no point running 18 checks against a missing image

if ! docker image inspect "$IMAGE" > /dev/null 2>&1; then
    echo "test.sh: image '$IMAGE' not found - build it first:"
    echo "         docker build -t $IMAGE ."
    exit 2
fi

echo "fitpath end-to-end tests against $IMAGE"
echo

# ---------------------------------------------------------------------
echo "results that should succeed"

check "cut reaches the goal in 10 weeks" 0 \
      "result: goal 85.0 kg reached in 10 weeks" \
      "${BASE[@]}" goal=85 pace=normal

check "week 1 row matches the hand calculation" 0 \
      "   1    89.50   1905   2953    2403   -0.50" \
      "${BASE[@]}" goal=85 pace=normal

check "safety floor marks weeks with F" 0 \
      "   1    49.89   1189   1427    1308   -0.11  F" \
      sex=f age=30 height=160 weight=50 goal=49 activity=sedentary pace=fast

check "bulk gains 2 kg in 8 weeks" 0 \
      "result: goal 72.0 kg reached in 8 weeks" \
      sex=m age=20 height=175 weight=70 goal=72 activity=active pace=slow

# Same input in a different order must give byte-for-byte the same output.
run_fitpath "${BASE[@]}" goal=85 pace=normal
in_order=$OUTPUT
run_fitpath pace=normal activity=moderate goal=85 weight=90 height=180 age=25 sex=m
if [ "$OUTPUT" = "$in_order" ]; then
    pass "key order does not change the result"
else
    fail "key order does not change the result" "outputs differ"
fi

# ---------------------------------------------------------------------
echo
echo "valid input, but no normal answer (3x codes)"

check "a year is not enough -> exit 31 with a hint" 31 \
      "hint: run fitpath again from weight=82.9" \
      sex=f age=40 height=160 weight=90 goal=50 activity=sedentary pace=slow

check "goal equal to weight -> exit 30" 30 \
      "goal equals current weight" \
      "${BASE[@]}" goal=90 pace=normal

# ---------------------------------------------------------------------
echo
echo "malformed command lines (1x codes)"

check "no arguments -> exit 10 + usage" 10 "usage: fitpath"
check "missing key -> exit 10"          10 "missing key 'pace'"   "${BASE[@]}" goal=85
check "unknown key -> exit 11"          11 "unknown key in 'mood=happy'" \
      "${BASE[@]}" goal=85 pace=normal mood=happy
check "repeated key -> exit 12"         12 "key 'pace' given twice" \
      "${BASE[@]}" goal=85 pace=normal pace=fast
check "word without '=' -> exit 13"     13 "'pace' is not in key=value form" \
      "${BASE[@]}" goal=85 pace

# ---------------------------------------------------------------------
echo
echo "bad values (2x codes)"

check "unit in a number -> exit 20"     20 "weight: '90kg' is not a number" \
      sex=m age=25 height=180 weight=90kg goal=85 activity=moderate pace=normal
check "age below 16 -> exit 21"         21 "age must be between 16 and 100" \
      sex=m age=15 height=180 weight=90 goal=85 activity=moderate pace=normal
check "unknown activity -> exit 22"     22 "activity: unknown value 'couch'" \
      sex=m age=25 height=180 weight=90 goal=85 activity=couch pace=normal

# Errors belong on stderr so a script reading stdout never mistakes an
# error message for a result.
stdout_only=$(docker run --rm "$IMAGE" "${BASE[@]}" goal=85 pace=warp 2>/dev/null)
if [ -z "$stdout_only" ]; then
    pass "error messages go to stderr, not stdout"
else
    fail "error messages go to stderr, not stdout" "stdout was: $stdout_only"
fi

# ---------------------------------------------------------------------
echo
echo "image properties"

user=$(docker image inspect -f '{{.Config.User}}' "$IMAGE")
if [ -n "$user" ] && [ "$user" != "root" ] && [ "$user" != "0" ]; then
    pass "image runs as a non-root user ($user)"
else
    fail "image runs as a non-root user" "user is '${user:-<empty>, so root>}'"
fi

version=$(docker image inspect \
          -f '{{index .Config.Labels "org.opencontainers.image.version"}}' "$IMAGE")
if [ -n "$version" ] && [ "$version" != "<no value>" ]; then
    pass "image has a version label ($version)"
else
    fail "image has a version label" "label missing"
fi

# ---------------------------------------------------------------------
total=$((passed + failed))
echo
echo "test.sh: $passed/$total checks passed (log: $LOG_FILE)"
log "SUMMARY $passed/$total passed"

[ "$failed" -eq 0 ]
