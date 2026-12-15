#!/bin/sh
# heavy.sh <command> [args...]
# Runs a resource-hungry command (build, test run, benchmark) only when no other agent or
# session is running one: a machine-wide lock, so parallel agents take turns instead of
# exhausting RAM. Also caps build and test parallelism.
#
#   tools/heavy.sh cmake --build --preset dev
#   tools/heavy.sh ctest --preset dev
#
# OE_HEAVY_JOBS (default 4) sets the build and test parallelism inside the lock.
# The lock is a directory; a lock left by a dead process is taken over.

lock="${TMPDIR:-/tmp}/openemery-heavy.lock"
jobs="${OE_HEAVY_JOBS:-4}"
waited=0
while ! mkdir "$lock" 2>/dev/null; do
    holder=$(cat "$lock/pid" 2>/dev/null)
    if [ -n "$holder" ] && ! kill -0 "$holder" 2>/dev/null; then
        rm -rf "$lock" # holder died
        continue
    fi
    if [ $((waited % 60)) -eq 0 ]; then
        echo "heavy.sh: waiting for the lock (held by pid ${holder:-?}: $(cat "$lock/cmd" 2>/dev/null))" >&2
    fi
    sleep 5
    waited=$((waited + 5))
done
echo $$ > "$lock/pid"
echo "$*" > "$lock/cmd"
trap 'rm -rf "$lock"' EXIT INT TERM HUP

export CMAKE_BUILD_PARALLEL_LEVEL="$jobs"
export CTEST_PARALLEL_LEVEL="$jobs"
# Fresh configures of branches older than the OE_USE_CCACHE option still get ccache.
if command -v ccache >/dev/null 2>&1; then
    export CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache
fi
# The test presets ask for every core ("jobs": 0), which beats the variable: pass -j.
case "$1" in
    ctest) cmd="$1"; shift; exec_args="$cmd -j $jobs" ;;
    *) exec_args="" ;;
esac
if [ -n "$exec_args" ]; then
    $exec_args "$@"
else
    "$@"
fi
