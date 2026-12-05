#!/bin/bash
set -u

cd /workspace
shopt -s globstar nullglob

OUTPUT_LIMIT=48000
TEMP_DIR="$(mktemp -d /tmp/memora-output.XXXXXX)"
trap 'rm -rf "$TEMP_DIR"' EXIT

# Emit at most LIMIT bytes and append a marker only when data was discarded.
limit_file() {
    local file="$1"
    local limit="$2"
    local marker="$3"
    local size

    size="$(wc -c < "$file")"
    head -c "$limit" "$file"

    if (( size > limit )); then
        printf '\n%s\n' "$marker"
    fi
}

sources=(/workspace/**/*.cpp /workspace/**/*.cc /workspace/**/*.cxx)

if [ "${#sources[@]}" -eq 0 ]; then
    echo "No C++ source files were found." >&2
    exit 2
fi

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
    > "$TEMP_DIR/compiler.stdout" \
    2> "$TEMP_DIR/compiler.stderr"

compile_status=$?

limit_file "$TEMP_DIR/compiler.stdout" "$OUTPUT_LIMIT" \
    MEMORA_OUTPUT_TRUNCATED_STDOUT
limit_file "$TEMP_DIR/compiler.stderr" "$OUTPUT_LIMIT" \
    MEMORA_OUTPUT_TRUNCATED_STDERR >&2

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
    > "$TEMP_DIR/program.stdout" \
    2> "$TEMP_DIR/program.stderr"

status=$?

limit_file "$TEMP_DIR/program.stdout" "$OUTPUT_LIMIT" \
    MEMORA_OUTPUT_TRUNCATED_STDOUT
limit_file "$TEMP_DIR/program.stderr" "$OUTPUT_LIMIT" \
    MEMORA_OUTPUT_TRUNCATED_STDERR >&2

if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
    echo "Program exceeded the 2-second execution limit." >&2
fi

exit "$status"
