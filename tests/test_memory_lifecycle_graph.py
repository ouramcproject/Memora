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
graph = data["memory_summary"]["lifecycle_graph"]

nodes = graph["nodes"]
edges = graph["edges"]

assert graph["evidence"] == "static_ast"
assert graph["runtime_confirmed"] is False
assert graph["node_count"] == len(nodes)
assert graph["edge_count"] == len(edges)

node_by_id = {node["id"]: node for node in nodes}
assert len(node_by_id) == len(nodes), "Graph node IDs must be unique."

for node in nodes:
    assert node["id"]
    assert node["node_type"] in {
        "memory_variable", "memory_event", "memory_warning"
    }

for edge in edges:
    assert edge["id"]
    assert edge["source"] in node_by_id
    assert edge["target"] in node_by_id

    source = node_by_id[edge["source"]]
    target = node_by_id[edge["target"]]

    if edge["edge_type"] == "has_memory_event":
        assert source["node_type"] == "memory_variable"
        assert target["node_type"] == "memory_event"
    elif edge["edge_type"] == "has_memory_warning":
        assert source["node_type"] == "memory_variable"
        assert target["node_type"] == "memory_warning"
    else:
        raise AssertionError(f"Unknown edge type: {edge['edge_type']}")

node_types = {node["node_type"] for node in nodes}
assert "memory_variable" in node_types
assert "memory_event" in node_types
assert "memory_warning" in node_types

# Every event node must have a corresponding variable-to-event edge.
event_nodes = [
    node for node in nodes
    if node["node_type"] == "memory_event"
]
event_targets = {
    edge["target"] for edge in edges
    if edge["edge_type"] == "has_memory_event"
}
assert all(node["id"] in event_targets for node in event_nodes)

print("Memory lifecycle graph tests passed.")
