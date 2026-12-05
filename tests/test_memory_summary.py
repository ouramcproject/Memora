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

events = data["allocation_events"]
warnings = data["memory_warnings"]
summary = data["memory_summary"]

allocation_operations = {"new", "new_array", "malloc", "calloc"}
release_operations = {"delete", "delete_array", "free"}

event_counts = Counter(
    event["operation"] for event in events
)

expected_allocations = {
    operation: count
    for operation, count in event_counts.items()
    if operation in allocation_operations
}

expected_releases = {
    operation: count
    for operation, count in event_counts.items()
    if operation in release_operations
}

warning_counts = Counter(
    warning["kind"] for warning in warnings
)

assert summary["evidence"] == "static_ast"
assert summary["runtime_confirmed"] is False
assert "static source evidence only" in summary["analysis_scope"]

assert summary["total_event_count"] == len(events)
assert summary["allocation_count"] == sum(expected_allocations.values())
assert summary["release_count"] == sum(expected_releases.values())
assert summary["other_event_count"] == (
    len(events)
    - sum(expected_allocations.values())
    - sum(expected_releases.values())
)
assert summary["warning_count"] == len(warnings)

assert summary["allocation_operations"] == expected_allocations
assert summary["release_operations"] == expected_releases
assert summary["warning_categories"] == dict(warning_counts)

print("Memory summary regression tests passed.")
