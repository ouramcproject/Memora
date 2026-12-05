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
node_by_id = {node["id"]: node for node in nodes}

assert len(node_by_id) == len(nodes), "Duplicate graph node IDs."

variables = [
    node for node in nodes
    if node["node_type"] == "project_variable"
]

assert variables, "Expected source variable nodes."

widget_variables = [
    node for node in variables
    if node.get("name") == "widget"
]

assert widget_variables, "Expected Widget pointer declaration."

widget = widget_variables[0]
assert widget["declared_type"]
assert widget["type_resolution"] == "unique"

type_edges = [
    edge for edge in edges
    if edge["edge_type"] == "declared_as_type"
]

assert type_edges, "Expected variable-to-type relationship."

for edge in edges:
    assert edge["source"] in node_by_id
    assert edge["target"] in node_by_id

for edge in type_edges:
    assert node_by_id[edge["source"]]["node_type"] == "project_variable"
    assert node_by_id[edge["target"]]["node_type"] == "project_type"

lifecycle_edges = [
    edge for edge in edges
    if edge["edge_type"] == "has_memory_lifecycle"
]

assert lifecycle_edges, "Expected source variable to memory lifecycle link."

assert all(
    node_by_id[edge["source"]]["node_type"] == "project_variable"
    and node_by_id[edge["target"]]["node_type"] == "memory_variable"
    for edge in lifecycle_edges
)

print("Variable-to-type graph tests passed.")
