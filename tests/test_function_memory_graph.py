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
graph = data["function_memory_graph"]

assert graph["schema_version"] == "1.0"
assert graph["evidence"] == "static_ast"
assert graph["runtime_confirmed"] is False

assert graph["integrity"]["validated"] is True
assert graph["integrity"]["valid"] is True
assert graph["integrity"]["dangling_edges"] == 0

nodes = graph["nodes"]
edges = graph["edges"]

ids = [node["id"] for node in nodes]
assert len(ids) == len(set(ids))

known = set(ids)

functions = [
    node for node in nodes
    if node["node_type"] == "function_memory"
]

activities = [
    node for node in nodes
    if node["node_type"] == "memory_activity"
]

assert graph["node_count"] == len(nodes)
assert graph["edge_count"] == len(edges)
assert graph["metrics"]["function_count"] == len(functions)
assert graph["metrics"]["activity_node_count"] == len(activities)

for edge in edges:
    assert edge["source"] in known
    assert edge["target"] in known
    assert edge["edge_type"] == "has_memory_activity"
    assert edge["evidence"] == "static_ast"

    source = next(n for n in functions if n["id"] == edge["source"])
    target = next(n for n in activities if n["id"] == edge["target"])

    assert source["function"] == target["function"]
    assert source["file"] == target["file"]
    assert edge["count"] == target["count"]

assert all(
    node["evidence"] == "static_ast"
    and node["runtime_confirmed"] is False
    for node in nodes
)

assert graph["metrics"]["allocation_count"] == sum(
    node["allocation_count"] for node in functions
)
assert graph["metrics"]["release_count"] == sum(
    node["release_count"] for node in functions
)
assert graph["metrics"]["warning_count"] == sum(
    node["warning_count"] for node in functions
)

print("Function memory graph tests passed.")
