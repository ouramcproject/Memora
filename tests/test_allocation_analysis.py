import json
import subprocess
import sys
from collections import Counter

analyzer, fixture = sys.argv[1:3]

result = subprocess.run(
    [analyzer, fixture],
    capture_output=True,
    text=True
)

if result.returncode != 0:
    print("Analyzer execution failed:")
    print(result.stderr)
    sys.exit(1)

try:
    data = json.loads(result.stdout)
except json.JSONDecodeError as error:
    print("Invalid JSON:", error)
    print(result.stdout)
    sys.exit(1)

events = data.get("allocation_events", [])

actual = Counter(event["operation"] for event in events)

expected = Counter({
    "new": 1,
    "new_array": 1,
    "delete": 1,
    "delete_array": 1,
    "malloc": 1,
    "calloc": 1,
    "realloc": 1,
    "free": 2,
})

assert actual == expected, (
    f"Allocation event mismatch.\n"
    f"Expected: {expected}\n"
    f"Actual: {actual}"
)

assert all(event["function"] == "main" for event in events)

assert all(
    event["evidence"] == "static_ast"
    for event in events
)

assert all(
    event["family"] == (
        "cxx" if event["operation"] in
        ("new", "new_array", "delete", "delete_array")
        else "c_heap"
    )
    for event in events
)

print("Memora Allocation Analysis Tests: PASSED")
print("Total allocation events:", len(events))
print("Operations:", dict(actual))
