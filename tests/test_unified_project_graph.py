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
graph = data["project_graph"]

nodes = graph["nodes"]
edges = graph["edges"]

assert graph["schema_version"] == "1.0"
assert graph["evidence"] == "static_analysis"
assert graph["runtime_confirmed"] is False
assert graph["node_count"] == len(nodes)
assert graph["edge_count"] == len(edges)

node_by_id = {node["id"]: node for node in nodes}
assert len(node_by_id) == len(nodes), "Duplicate unified graph node IDs."

for node in nodes:
    assert node["id"]
    assert node["node_type"]
    assert node["source_graph"] in {
        "dependency_graph",
        "memory_lifecycle_graph",
        "clang_variable_declarations",
    }

for edge in edges:
    assert edge["id"]
    assert edge["source"] in node_by_id
    assert edge["target"] in node_by_id

    source = node_by_id[edge["source"]]
    target = node_by_id[edge["target"]]

    if edge["edge_type"] == "type_dependency":
        assert source["node_type"] == "project_type"
        assert target["node_type"] == "project_type"
    elif edge["edge_type"] in {
        "has_memory_event",
        "has_memory_warning",
    }:
        assert edge["source_graph"] == "memory_lifecycle_graph"
    elif edge["edge_type"] == "declared_as_type":
        assert source["node_type"] == "project_variable"
        assert target["node_type"] == "project_type"
    elif edge["edge_type"] == "has_memory_lifecycle":
        assert source["node_type"] == "project_variable"
        assert target["node_type"] == "memory_variable"
    else:
        raise AssertionError(f"Unexpected edge type: {edge['edge_type']}")

assert any(
    node["node_type"] == "memory_variable"
    for node in nodes
)
assert any(
    node["node_type"] == "memory_event"
    for node in nodes
)

# Existing graph outputs must remain available.
assert "dependency_graph" in data
assert "type_nodes" in data
assert "type_dependencies" in data
assert "memory_summary" in data
assert "lifecycle_graph" in data["memory_summary"]

print("Unified project graph tests passed.")
