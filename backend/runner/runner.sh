#!/bin/bash
set -u

cd /workspace
shopt -s globstar nullglob

# Keep at most LIMIT bytes, detect overflow using one extra byte, and drain
# the remaining input so the producer does not block on a full pipe.
limit_stream() {
    local limit="$1"
    local marker="$2"
    local temporary_file
    local captured_bytes

    temporary_file="$(mktemp /tmp/memora-output.XXXXXX)"
    head -c "$((limit + 1))" > "$temporary_file"
    cat >/dev/null

    captured_bytes="$(wc -c < "$temporary_file")"
    head -c "$limit" "$temporary_file"

    if (( captured_bytes > limit )); then
        printf '\\n%s\\n' "$marker"
    fi

    rm -f "$temporary_file"
}

sources=(/workspace/**/*.cpp /workspace/**/*.cc /workspace/**/*.cxx)

if [ "${#sources[@]}" -eq 0 ]; then
    echo "No C++ source files were found." >&2
    exit 2
fi

# Add every submitted directory as an include path.
include_flags=()
while IFS= read -r -d '' directory; do
    include_flags+=("-I${directory}")
done < <(find /workspace -type d -print0)

echo "=== C++17 COMPILATION ==="

timeout -k 1s 5s g++ \
    -std=c++17 -O2 -pipe -Wall -Wextra -Wpedantic \
    "${include_flags[@]}" \
    "${sources[@]}" \
    -o /tmp/memora_program \
    2> >(limit_stream 48000 MEMORA_OUTPUT_TRUNCATED_STDERR >&2)

compile_status=$?
wait

if [ "$compile_status" -ne 0 ]; then
    if [ "$compile_status" -eq 124 ] || [ "$compile_status" -eq 137 ]; then
        echo "Compilation exceeded the 5-second limit." >&2
    fi
    exit "$compile_status"
fi

echo "MEMORA_COMPILE_OK"
echo "=== PROGRAM OUTPUT ==="

timeout -k 1s 2s /tmp/memora_program \
    < /workspace/.memora_stdin \
    > >(limit_stream 48000 MEMORA_OUTPUT_TRUNCATED_STDOUT) \
    2> >(limit_stream 48000 MEMORA_OUTPUT_TRUNCATED_STDERR >&2)

status=$?
wait

if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
    echo "Program exceeded the 2-second execution limit." >&2
fi

exit "$status"
