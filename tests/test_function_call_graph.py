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
graph = data["function_call_graph"]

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

assert graph["node_count"] == len(nodes)
assert graph["edge_count"] == len(edges)

incoming = Counter()
outgoing = Counter()

for edge in edges:
    assert edge["source"] in known
    assert edge["target"] in known
    assert edge["edge_type"] == "calls"
    assert edge["evidence"] == "static_ast"
    assert edge["runtime_confirmed"] is False

    outgoing[edge["source"]] += 1
    incoming[edge["target"]] += 1

for node in nodes:
    assert node["node_type"] == "function"
    assert node["incoming_call_count"] == incoming[node["id"]]
    assert node["outgoing_call_count"] == outgoing[node["id"]]

metrics = graph["metrics"]
assert metrics["function_count"] == len(nodes)
assert metrics["call_site_count"] == len(edges)
assert metrics["total_incoming_calls"] == len(edges)
assert metrics["total_outgoing_calls"] == len(edges)

print("Function call graph tests passed.")
