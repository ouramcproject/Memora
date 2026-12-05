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
graph = data["project_graph"]
integrity = graph["integrity"]

nodes = graph["nodes"]
edges = graph["edges"]

assert integrity["validated"] is True
assert integrity["valid"] is True
assert integrity["duplicate_node_ids"] == 0
assert integrity["dangling_edges"] == 0

node_ids = [node["id"] for node in nodes]
assert len(node_ids) == len(set(node_ids))

known_ids = set(node_ids)

for edge in edges:
    assert edge["source"] in known_ids
    assert edge["target"] in known_ids

node_counts = Counter(node["node_type"] for node in nodes)
edge_counts = Counter(edge["edge_type"] for edge in edges)

assert integrity["node_category_counts"] == dict(node_counts)
assert integrity["edge_category_counts"] == dict(edge_counts)

variables = [
    node for node in nodes
    if node["node_type"] == "project_variable"
]

resolved = sum(
    node.get("type_resolution") == "unique"
    for node in variables
)
ambiguous = sum(
    node.get("type_resolution") == "ambiguous"
    for node in variables
)
unresolved = sum(
    node.get("type_resolution") == "unresolved"
    for node in variables
)

assert integrity["source_variables_with_unique_type"] == resolved
assert integrity["source_variables_with_ambiguous_type"] == ambiguous
assert integrity["source_variables_with_unresolved_type"] == unresolved

assert resolved + ambiguous + unresolved == len(variables)

print("Project graph integrity tests passed.")
