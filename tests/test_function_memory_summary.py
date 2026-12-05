#!/usr/bin/env python3

import json
import subprocess
import sys
from collections import Counter

analyzer, fixture = sys.argv[1:3]

result = subprocess.run(
    [analyzer, fixture],
    capture_output=True,
    text=True,
    check=True,
)

data = json.loads(result.stdout)
summary = data["memory_summary"]
functions = summary["function_summaries"]

assert functions, "Expected per-function summaries."

# A function is identified by both source file and function name.
keys = [
    (item["file"], item["function"])
    for item in functions
]
assert len(keys) == len(set(keys)), "Duplicate function summary keys."

assert all(item["file"] and item["function"] for item in functions)

assert sum(item["event_count"] for item in functions) == (
    summary["total_event_count"]
)
assert sum(item["allocation_count"] for item in functions) == (
    summary["allocation_count"]
)
assert sum(item["release_count"] for item in functions) == (
    summary["release_count"]
)
assert sum(item["other_event_count"] for item in functions) == (
    summary["other_event_count"]
)
assert sum(item["warning_count"] for item in functions) == (
    summary["warning_count"]
)

for item in functions:
    assert item["event_count"] == (
        item["allocation_count"]
        + item["release_count"]
        + item["other_event_count"]
    )

    assert sum(item["warning_categories"].values()) == (
        item["warning_count"]
    )

# The fixture contains functions with different memory behaviors.
by_name = {}
for item in functions:
    by_name.setdefault(item["function"], []).append(item)

assert "potential_leak" in by_name
assert "allocator_mismatch" in by_name
assert "safe_realloc" in by_name

assert any(item["warning_count"] > 0 for item in by_name["potential_leak"])
assert any(item["warning_count"] > 0 for item in by_name["allocator_mismatch"])
assert all(item["warning_count"] == 0 for item in by_name["safe_realloc"])

print("Per-function memory summary tests passed.")
