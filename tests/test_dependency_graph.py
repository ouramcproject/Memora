import json
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
analyzer = root / "build" / "memora_analyze"
fixture = root / "tests" / "fixtures" / "dependency_graph"

command = [
    str(analyzer),
    "--compdb",
    str(fixture),
    str(fixture / "graph_types.cpp"),
    str(fixture / "graph_main.cpp"),
]

result = subprocess.run(
    command,
    cwd=root,
    capture_output=True,
    text=True,
)

if result.returncode != 0:
    print(result.stdout)
    print(result.stderr, file=sys.stderr)
    raise SystemExit(result.returncode)

try:
    data = json.loads(result.stdout)
except json.JSONDecodeError as error:
    raise SystemExit(f"Analyzer did not produce valid JSON: {error}")

nodes = data.get("type_nodes", [])
edges = data.get("type_dependencies", [])
summary = data.get("dependency_graph", {})

assert nodes, "Dependency graph contains no nodes"
assert edges, "Dependency graph contains no edges"

node_ids = {node.get("id") for node in nodes}

assert None not in node_ids, "A graph node has no ID"

for node in nodes:
    assert node.get("name"), "A graph node has no name"
    assert node.get("kind"), "A graph node has no kind"

for edge in edges:
    assert edge.get("relationship"), "Dependency edge has no relationship"
    assert edge.get("location"), "Dependency edge has no source location"
    assert edge["location"].get("file"), "Dependency location has no file"
    assert edge["location"].get("line"), "Dependency location has no line"

    source_id = edge.get("source_type_id")
    target_id = edge.get("target_type_id")

    if source_id:
        assert source_id in node_ids, "Edge source references an unknown node"

    if target_id:
        assert target_id in node_ids, "Edge target references an unknown node"

assert summary.get("node_count") == len(nodes), "Incorrect graph node count"
assert summary.get("edge_count") == len(edges), "Incorrect graph edge count"
incoming = {node_id: 0 for node_id in node_ids}
outgoing = {node_id: 0 for node_id in node_ids}

for edge in edges:
    source_id = edge["source_type_id"]
    target_id = edge["target_type_id"]
    outgoing[source_id] += 1
    incoming[target_id] += 1

for node in nodes:
    node_id = node["id"]
    assert node.get("incoming_dependencies") == incoming[node_id]
    assert node.get("outgoing_dependencies") == outgoing[node_id]
    assert node.get("coupling_score") == (
        incoming[node_id] + outgoing[node_id]
    )

ranking = summary.get("most_coupled_types", [])
assert ranking, "Coupling ranking is missing"
assert len(ranking) <= 10, "Coupling ranking exceeds its limit"

scores = [entry["coupling_score"] for entry in ranking]
assert scores == sorted(scores, reverse=True), (
    "Coupling ranking is not ordered by descending score"
)

for index, entry in enumerate(ranking, 1):
    assert entry.get("rank") == index
    assert entry.get("id") in node_ids
    assert entry.get("name")
    assert entry.get("incoming_dependencies") is not None
    assert entry.get("outgoing_dependencies") is not None

expected_maximum = max(
    (node["coupling_score"] for node in nodes),
    default=0,
)
assert summary.get("maximum_coupling_score") == expected_maximum

expected_average = (
    sum(node["coupling_score"] for node in nodes) / len(nodes)
    if nodes else 0.0
)
assert abs(
    summary.get("average_coupling_score", -1) - expected_average
) < 0.000001

assert summary.get("integrity_status") == "valid", (
    f"Graph integrity is not complete: {summary}"
)

assert summary.get("missing_source_nodes") == 0
assert summary.get("missing_target_nodes") == 0

edge_keys = set()

for edge in edges:
    key = (
        edge.get("relationship"),
        edge.get("source_type"),
        edge.get("target_type"),
        edge.get("location", {}).get("file"),
        edge.get("location", {}).get("line"),
    )
    assert key not in edge_keys, f"Duplicate dependency edge: {key}"
    edge_keys.add(key)


relationships = {
    edge.get("relationship")
    for edge in edges
}

expected = {"inherits", "contains", "points_to", "references"}
missing = expected - relationships

assert not missing, f"Expected graph relationships are missing: {sorted(missing)}"

print("Dependency graph regression checks passed.")
print(f"Nodes: {len(nodes)}")
print(f"Edges: {len(edges)}")
print(f"Relationships: {', '.join(sorted(relationships))}")
print(f"Integrity: {summary.get('integrity_status')}")
