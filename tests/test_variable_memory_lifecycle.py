#!/usr/bin/env python3

import json
import subprocess
import sys

analyzer, fixture = sys.argv[1:3]

result = subprocess.run(
    [analyzer, fixture],
    capture_output=True,
    text=True,
    check=True,
)

data = json.loads(result.stdout)
summary = data["memory_summary"]
variables = summary["variable_summaries"]

assert variables, "Expected variable lifecycle summaries."

keys = [
    (item["file"], item["function"], item["variable"])
    for item in variables
]
assert len(keys) == len(set(keys)), "Duplicate variable summary keys."

for item in variables:
    assert item["file"]
    assert item["function"]
    assert item["variable"]
    assert item["status"]
    assert item["event_count"] == len(item["events"])

    assert item["event_count"] == (
        item["allocation_count"]
        + item["reallocation_count"]
        + item["release_count"]
    )

    assert sum(item["warning_categories"].values()) == (
        item["warning_count"]
    )

    for event in item["events"]:
        assert event["operation"]
        assert event["role"] in {
            "allocation", "reallocation", "release", "other"
        }
        assert event["location"]["file"]
        assert event["location"]["line"] > 0

by_function = {}
for item in variables:
    by_function.setdefault(item["function"], []).append(item)

assert any(
    item["status"] == "potentially_unreleased"
    for item in by_function["potential_leak"]
)

assert any(
    item["status"] == "allocator_mismatch"
    for item in by_function["allocator_mismatch"]
)

assert any(
    item["status"] == "reassigned_before_release"
    for item in by_function["pointer_reassignment"]
)

assert any(
    item["status"] == "release_observed"
    for item in by_function["safe_realloc"]
)

print("Variable memory lifecycle tests passed.")
