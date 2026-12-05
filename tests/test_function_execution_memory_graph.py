import json
import subprocess
import sys
import tempfile
from pathlib import Path

analyzer = Path(sys.argv[1]).resolve()
fixture = Path(sys.argv[2]).resolve()

result = subprocess.run(
    [str(analyzer), str(fixture)],
    check=True,
    capture_output=True,
    text=True,
)

data = json.loads(result.stdout)
graph = data["function_execution_memory_graph"]

assert graph["schema_version"] == "1.0"
assert graph["evidence"] == "static_ast"
assert graph["runtime_confirmed"] is False
assert graph["integrity"]["validated"] is True
assert graph["integrity"]["valid"] is True
assert graph["integrity"]["dangling_edges"] == 0

nodes = graph["nodes"]
edges = graph["edges"]

node_ids = [node["id"] for node in nodes]
assert len(node_ids) == len(set(node_ids))
known_ids = set(node_ids)

for edge in edges:
    assert edge["source"] in known_ids
    assert edge["target"] in known_ids

node_types = {node["node_type"] for node in nodes}
assert "call_function" in node_types
assert "function_memory" in node_types
assert "memory_activity" in node_types

edge_types = {edge["edge_type"] for edge in edges}
assert "calls" in edge_types
assert "has_memory_activity" in edge_types

metrics = graph["metrics"]
assert metrics["call_function_node_count"] > 0
assert metrics["memory_node_count"] > 0
assert metrics["call_edge_count"] > 0
assert metrics["memory_activity_edge_count"] > 0
assert (
    metrics["memory_profile_link_count"]
    + metrics["ambiguous_function_matches"]
    + metrics["unresolved_function_matches"]
    == metrics["call_function_node_count"]
)

print("Function execution-memory graph tests passed.")
