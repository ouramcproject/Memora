#!/bin/sh
set -eu

cd /workspace
set -- /workspace/*.cpp /workspace/*.cc /workspace/*.cxx
valid_sources=""
for source in "$@"; do
    if [ -f "$source" ]; then
        valid_sources="$valid_sources \"$source\""
    fi
done

if [ -z "$valid_sources" ]; then
    echo "No C++ source files were found." >&2
    exit 2
fi

echo "=== C++17 COMPILATION ==="
# Source names are restricted by the API; build an argument list without eval.
set --
for source in /workspace/*.cpp /workspace/*.cc /workspace/*.cxx; do
    [ -f "$source" ] && set -- "$@" "$source"
done

if ! timeout -k 1s 5s g++ -std=c++17 -O2 -pipe -Wall -Wextra -Wpedantic "$@" -o /tmp/memora_program; then
    exit $?
fi

echo "MEMORA_COMPILE_OK"
echo "=== PROGRAM OUTPUT ==="
set +e
timeout -k 1s 2s /tmp/memora_program < /workspace/.memora_stdin
status=$?
set -e
if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
    echo "Program exceeded the 2-second execution limit." >&2
fi
exit "$status"
