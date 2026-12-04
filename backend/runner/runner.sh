#!/bin/bash
set -u
cd /workspace

mapfile -d '' sources < <(
    find /workspace -type f \\( -name '*.cpp' -o -name '*.cc' -o -name '*.cxx' \\) -print0 | sort -z
)
if [ "${#sources[@]}" -eq 0 ]; then
    echo "No C++ source files were found." >&2
    exit 2
fi

echo "=== C++17 COMPILATION ==="
if timeout -k 1s 5s g++ -std=c++17 -O2 -pipe -Wall -Wextra -Wpedantic "${sources[@]}" -o /tmp/memora_program; then
    :
else
    status=$?
    if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
        echo "Compilation exceeded the 5-second limit." >&2
    fi
    exit "$status"
fi

echo "MEMORA_COMPILE_OK"
echo "=== PROGRAM OUTPUT ==="
timeout -k 1s 2s /tmp/memora_program < /workspace/.memora_stdin
status=$?
if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
    echo "Program exceeded the 2-second execution limit." >&2
fi
exit "$status"
