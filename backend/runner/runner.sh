#!/bin/bash
set -u
set -o pipefail

cd /workspace
shopt -s globstar nullglob

sources=(/workspace/**/*.cpp /workspace/**/*.cc /workspace/**/*.cxx)

if [ "${#sources[@]}" -eq 0 ]; then
    echo "No C++ source files were found." >&2
    exit 2
fi

# Add every submitted directory as an include path. This supports nested
# project layouts such as src/, include/, headers/, and module directories.
include_flags=()
while IFS= read -r -d '' directory; do
    include_flags+=("-I${directory}")
done < <(find /workspace -type d -print0)

echo "=== C++17 COMPILATION ==="

if timeout -k 1s 5s g++ \
    -std=c++17 -O2 -pipe -Wall -Wextra -Wpedantic \
    "${include_flags[@]}" \
    "${sources[@]}" \
    -o /tmp/memora_program \
    2> >({ head -c 48000; cat >/dev/null; } >&2)
then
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

timeout -k 1s 2s /tmp/memora_program \
    < /workspace/.memora_stdin \
    2> >({ head -c 48000; cat >/dev/null; } >&2) \
    | { head -c 48000; cat >/dev/null; }

status=$?

if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
    echo "Program exceeded the 2-second execution limit." >&2
fi

exit "$status"
