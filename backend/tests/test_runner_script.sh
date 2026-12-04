#!/usr/bin/env bash
set -euo pipefail

image="${1:-memora-cpp-runner:latest}"
job="$(mktemp -d)"
trap 'rm -rf "$job"' EXIT
mkdir -p "$job/src"
cat > "$job/src/main.cpp" <<'CPP'
#include <iostream>
int multiply(int, int);
int main() {
    int a = 0, b = 0;
    if (!(std::cin >> a >> b)) return 3;
    std::cout << multiply(a, b) << '\n';
}
CPP
cat > "$job/src/math.cpp" <<'CPP'
int multiply(int a, int b) { return a * b; }
CPP
printf '6 7\n' > "$job/.memora_stdin"
chmod 755 "$job" "$job/src"
docker run --rm --network none --memory 256m --memory-swap 256m \
    --cpus 1.0 --pids-limit 64 --read-only \
    --tmpfs /tmp:rw,exec,nosuid,nodev,size=64m,uid=65534,gid=65534 \
    --security-opt no-new-privileges --cap-drop ALL --user 65534:65534 \
    --ulimit cpu=5:5 --ulimit fsize=1048576:1048576 \
    --mount "type=bind,src=$job,dst=/workspace,readonly" \
    --entrypoint /runner.sh "$image" > "$job/output.txt"
grep -q "MEMORA_COMPILE_OK" "$job/output.txt"
grep -q '^42$' "$job/output.txt"
echo "PASS: multi-file C++17 compile/run with stdin"
