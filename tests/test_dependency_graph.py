import json
import subprocess
import tempfile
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

# Independently verify graph topology metrics.
unique_connections = {
    (edge["source_type_id"], edge["target_type_id"])
    for edge in edges
    if edge["source_type_id"] != edge["target_type_id"]
}

expected_isolated = sum(
    1 for node_id in node_ids
    if incoming[node_id] == 0 and outgoing[node_id] == 0
)

expected_outgoing_only = sum(
    1 for node_id in node_ids
    if incoming[node_id] == 0 and outgoing[node_id] > 0
)

expected_incoming_only = sum(
    1 for node_id in node_ids
    if incoming[node_id] > 0 and outgoing[node_id] == 0
)

expected_connected = sum(
    1 for node_id in node_ids
    if incoming[node_id] > 0 or outgoing[node_id] > 0
)

possible_connections = len(node_ids) * (len(node_ids) - 1)
expected_density = (
    len(unique_connections) / possible_connections
    if possible_connections else 0.0
)

assert summary.get("isolated_node_count") == expected_isolated
assert summary.get("outgoing_only_node_count") == expected_outgoing_only
assert summary.get("incoming_only_node_count") == expected_incoming_only
assert summary.get("connected_node_count") == expected_connected
assert summary.get("unique_connection_count") == len(unique_connections)
assert abs(summary.get("graph_density", -1) - expected_density) < 0.000001


# Independently verify weakly connected components.
undirected = {node_id: set() for node_id in node_ids}

for edge in edges:
    source_id = edge["source_type_id"]
    target_id = edge["target_type_id"]
    undirected[source_id].add(target_id)
    undirected[target_id].add(source_id)

expected_components = []
visited = set()

for start in sorted(node_ids):
    if start in visited:
        continue

    component = set()
    pending = [start]
    visited.add(start)

    while pending:
        current = pending.pop()
        component.add(current)

        for neighbor in undirected[current]:
            if neighbor not in visited:
                visited.add(neighbor)
                pending.append(neighbor)

    expected_components.append(component)

actual_groups = {}
for node in nodes:
    component_id = node.get("component_id")
    assert isinstance(component_id, int), (
        "Node is missing a valid component_id"
    )
    actual_groups.setdefault(component_id, set()).add(node["id"])

assert len(actual_groups) == len(expected_components), (
    "Incorrect weakly connected component count"
)

assert summary.get("connected_component_count") == len(expected_components)

expected_largest = max(
    (len(component) for component in expected_components),
    default=0,
)

assert summary.get("largest_component_size") == expected_largest

assert {
    frozenset(component) for component in actual_groups.values()
} == {
    frozenset(component) for component in expected_components
}, "Node component assignments do not match graph connectivity"


# Independently verify strongly connected components using Kosaraju's algorithm.
directed = {node_id: set() for node_id in node_ids}
reverse_directed = {node_id: set() for node_id in node_ids}

for edge in edges:
    source_id = edge["source_type_id"]
    target_id = edge["target_type_id"]
    directed[source_id].add(target_id)
    reverse_directed[target_id].add(source_id)

visited = set()
finish_order = []

def first_pass(node_id):
    visited.add(node_id)
    for neighbor in directed[node_id]:
        if neighbor not in visited:
            first_pass(neighbor)
    finish_order.append(node_id)

for node_id in sorted(node_ids):
    if node_id not in visited:
        first_pass(node_id)

visited.clear()
expected_strong_components = []

def second_pass(node_id, component):
    visited.add(node_id)
    component.add(node_id)
    for neighbor in reverse_directed[node_id]:
        if neighbor not in visited:
            second_pass(neighbor, component)

for node_id in reversed(finish_order):
    if node_id not in visited:
        component = set()
        second_pass(node_id, component)
        expected_strong_components.append(component)

actual_strong_groups = {}
for node in nodes:
    strong_id = node.get("strong_component_id")
    assert isinstance(strong_id, int), (
        "Node is missing a valid strong_component_id"
    )
    actual_strong_groups.setdefault(strong_id, set()).add(node["id"])

assert {
    frozenset(component)
    for component in actual_strong_groups.values()
} == {
    frozenset(component)
    for component in expected_strong_components
}, "Strong component assignments do not match directed graph connectivity"

assert summary.get("strongly_connected_component_count") == len(
    expected_strong_components
)

expected_cyclic_count = sum(
    1 for component in expected_strong_components
    if len(component) > 1
    or any(node_id in directed[node_id] for node_id in component)
)

assert summary.get("cyclic_component_count") == expected_cyclic_count

expected_largest_strong = max(
    (len(component) for component in expected_strong_components),
    default=0,
)

assert summary.get("largest_strong_component_size") == expected_largest_strong

reported_components = summary.get("strongly_connected_components", [])
assert len(reported_components) == len(expected_strong_components)

reported_groups = {}

for component in reported_components:
    members = component.get("members", [])
    member_ids = {member.get("id") for member in members}

    assert component.get("member_count") == len(members)
    assert member_ids
    assert all(member.get("name") for member in members)
    assert all(member.get("kind") for member in members)

    expected_is_cyclic = (
        len(member_ids) > 1
        or any(node_id in directed[node_id] for node_id in member_ids)
    )

    assert component.get("is_cyclic") is expected_is_cyclic
    reported_groups[frozenset(member_ids)] = component

assert set(reported_groups) == {
    frozenset(component)
    for component in expected_strong_components
}, "Reported SCC summary does not match independently calculated SCCs"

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


cycles = summary.get("circular_dependencies", [])

assert summary.get("circular_dependency_count") == len(cycles)
assert len(cycles) == 1, (
    f"Expected one circular dependency component, got: {cycles}"
)

cycle = cycles[0]
assert cycle.get("member_count") == 2

cycle_names = {
    member.get("name")
    for member in cycle.get("members", [])
}

assert cycle_names == {
    "memora_test::CycleA",
    "memora_test::CycleB",
}, f"Incorrect circular dependency members: {cycle_names}"


# Independently calculate transitive impact from the emitted graph edges.
adjacency = {node_id: set() for node_id in node_ids}
reverse_adjacency = {node_id: set() for node_id in node_ids}

for edge in edges:
    source_id = edge["source_type_id"]
    target_id = edge["target_type_id"]
    adjacency[source_id].add(target_id)
    reverse_adjacency[target_id].add(source_id)

def reachable(start, graph):
    visited = {start}
    pending = [start]

    while pending:
        current = pending.pop()
        for neighbor in graph[current]:
            if neighbor not in visited:
                visited.add(neighbor)
                pending.append(neighbor)

    visited.remove(start)
    return visited

for node in nodes:
    node_id = node["id"]

    expected_dependencies = reachable(node_id, adjacency)
    expected_dependents = reachable(node_id, reverse_adjacency)

    assert node.get("transitive_dependencies") == len(
        expected_dependencies
    ), f"Incorrect transitive dependencies for {node.get('name')}"

    assert node.get("transitive_dependents") == len(
        expected_dependents
    ), f"Incorrect transitive dependents for {node.get('name')}"

    assert node.get("direct_dependents") == len(
        reverse_adjacency[node_id]
    )

    assert node.get("change_impact_score") == len(
        expected_dependents
    )

impact_ranking = summary.get("most_impacted_types", [])

assert impact_ranking, "Impact ranking is missing"
assert len(impact_ranking) <= 10

impact_scores = [
    item["change_impact_score"] for item in impact_ranking
]

assert impact_scores == sorted(impact_scores, reverse=True), (
    "Impact ranking is not ordered by descending score"
)

expected_maximum_impact = max(
    (node["change_impact_score"] for node in nodes),
    default=0,
)

assert summary.get("maximum_change_impact_score") == (
    expected_maximum_impact
)

expected_average_impact = (
    sum(node["change_impact_score"] for node in nodes) / len(nodes)
    if nodes else 0.0
)

assert abs(
    summary.get("average_change_impact_score", -1)
    - expected_average_impact
) < 0.000001

print("Dependency graph regression checks passed.")
print(f"Nodes: {len(nodes)}")
print(f"Edges: {len(edges)}")
print(f"Relationships: {', '.join(sorted(relationships))}")
print(f"Integrity: {summary.get('integrity_status')}")


# Graph JSON and DOT export regression checks.
with tempfile.TemporaryDirectory() as temporary_directory:
    temporary_directory = Path(temporary_directory)
    json_path = temporary_directory / "architecture.json"
    dot_path = temporary_directory / "architecture.dot"

    result = subprocess.run(
        command + [
            "--graph-json-out", str(json_path),
            "--graph-dot-out", str(dot_path),
        ],
        cwd=root,
        capture_output=True,
        text=True,
    )

    assert result.returncode == 0, (
        result.stdout + result.stderr
    )
    assert json_path.is_file()
    assert dot_path.is_file()

    graph = json.loads(json_path.read_text())
    dot = dot_path.read_text()

    assert graph["format"] == "memora-dependency-graph"
    assert graph["schema_version"] == 1
    assert graph["node_count"] == len(graph["nodes"])
    assert graph["edge_count"] == len(graph["edges"])

    ids = {node["id"] for node in graph["nodes"]}
    assert all(
        edge["source"] in ids and edge["target"] in ids
        for edge in graph["edges"]
    )

    assert dot.startswith("digraph MemoraArchitecture {")
    assert dot.rstrip().endswith("}")
    assert "inherits" in dot
    assert "contains" in dot

print("Graph JSON and DOT export regression checks passed.")

# Namespace-filtered architecture export regression checks.
with tempfile.TemporaryDirectory() as temporary_directory:
    temporary_directory = Path(temporary_directory)
    json_path = temporary_directory / "namespace-architecture.json"
    dot_path = temporary_directory / "namespace-architecture.dot"

    result = subprocess.run(
        command + [
            "--graph-namespace", "memora_test",
            "--graph-json-out", str(json_path),
            "--graph-dot-out", str(dot_path),
        ],
        cwd=root,
        capture_output=True,
        text=True,
    )

    assert result.returncode == 0, result.stdout + result.stderr

    # The normal analyzer output must remain unfiltered.
    complete_data = json.loads(result.stdout)
    complete_nodes = complete_data.get("type_nodes", [])
    complete_edges = complete_data.get("type_dependencies", [])

    graph = json.loads(json_path.read_text())
    dot = dot_path.read_text()

    assert graph["namespace_filter"] == "memora_test"
    assert graph["filtered"] is True

    filtered_nodes = graph["nodes"]
    filtered_edges = graph["edges"]
    filtered_ids = {node["id"] for node in filtered_nodes}

    assert filtered_nodes, "Namespace export contains no nodes"

    for node in filtered_nodes:
        name = node["name"]
        assert (
            name == "memora_test" or name.startswith("memora_test::")
        ), f"Node outside selected namespace: {name}"

    for edge in filtered_edges:
        assert edge["source"] in filtered_ids
        assert edge["target"] in filtered_ids

    assert len(filtered_nodes) < len(complete_nodes), (
        "Namespace filter did not reduce the fixture graph"
    )

    assert len(complete_edges) > 0
    assert dot.startswith("digraph MemoraArchitecture {")
    assert dot.rstrip().endswith("}")

    for node in filtered_nodes:
        assert node["id"] in dot

    print("Namespace-filtered JSON and DOT export checks passed.")
    print(f"Filtered nodes: {len(filtered_nodes)}")
    print(f"Filtered edges: {len(filtered_edges)}")


# Qualified dependency graph query regression checks.
query_result = subprocess.run(
    command + ["--graph-query", "memora_test::Derived"],
    cwd=root,
    capture_output=True,
    text=True,
)

assert query_result.returncode == 0, (
    query_result.stdout + query_result.stderr
)

query_data = json.loads(query_result.stdout)
query = query_data.get("graph_query")

assert query is not None, "Missing graph_query output"
assert query.get("found") is True, query
assert query.get("name") == "memora_test::Derived"
assert query.get("kind") == "record"

nodes_by_id = {
    node["id"]: node
    for node in query_data.get("type_nodes", [])
}
edges = query_data.get("type_dependencies", [])

outgoing = {node_id: set() for node_id in nodes_by_id}
incoming = {node_id: set() for node_id in nodes_by_id}

for edge in edges:
    source_id = edge["source_type_id"]
    target_id = edge["target_type_id"]

    if source_id in nodes_by_id and target_id in nodes_by_id:
        outgoing[source_id].add(target_id)
        incoming[target_id].add(source_id)

matched_id = query["id"]

def reachable(start, adjacency):
    visited = set()
    pending = list(adjacency.get(start, set()))

    while pending:
        current = pending.pop()

        if current == start or current in visited:
            continue

        visited.add(current)
        pending.extend(adjacency.get(current, set()) - visited)

    return {
        nodes_by_id[node_id]["name"]
        for node_id in visited
    }

def direct_names(start, adjacency):
    return {
        nodes_by_id[node_id]["name"]
        for node_id in adjacency.get(start, set())
    }

assert set(query["direct_dependencies"]) == direct_names(
    matched_id, outgoing
)

assert set(query["direct_dependents"]) == direct_names(
    matched_id, incoming
)

assert set(query["transitive_dependencies"]) == reachable(
    matched_id, outgoing
)

assert set(query["transitive_dependents"]) == reachable(
    matched_id, incoming
)

assert isinstance(query.get("coupling_score"), int)
assert isinstance(query.get("change_impact_score"), int)
assert isinstance(query.get("in_circular_dependency"), bool)
assert isinstance(query.get("circular_component"), list)

# Unknown qualified names should return found=false without crashing.
missing_result = subprocess.run(
    command + ["--graph-query", "memora_test::DefinitelyMissingType"],
    cwd=root,
    capture_output=True,
    text=True,
)

assert missing_result.returncode == 0, (
    missing_result.stdout + missing_result.stderr
)

missing_data = json.loads(missing_result.stdout)

assert missing_data["graph_query"]["found"] is False

# Shortest path: Derived directly inherits Base.
path_result = subprocess.run(
    command + [
        "--graph-path-from", "memora_test::Derived",
        "--graph-path-to", "memora_test::Base",
    ],
    cwd=root, capture_output=True, text=True,
)

assert path_result.returncode == 0, (
    path_result.stdout + path_result.stderr
)

path = json.loads(path_result.stdout).get("graph_path")
assert path is not None, "Missing graph_path output"
assert path["found"] is True, path
assert path["status"] == "found"
assert path["path_length"] == 1

assert [node["name"] for node in path["nodes"]] == [
    "memora_test::Derived",
    "memora_test::Base",
]

assert len(path["edges"]) == 1
assert path["edges"][0]["relationship"] == "inherits"
assert path["edges"][0]["source"] == "memora_test::Derived"
assert path["edges"][0]["target"] == "memora_test::Base"

location = path["edges"][0].get("location")
assert isinstance(location, dict)
assert location.get("file")
assert isinstance(location.get("line"), int)

# A type has a valid zero-hop path to itself.
same_result = subprocess.run(
    command + [
        "--graph-path-from", "memora_test::Derived",
        "--graph-path-to", "memora_test::Derived",
    ],
    cwd=root, capture_output=True, text=True,
)

assert same_result.returncode == 0, (
    same_result.stdout + same_result.stderr
)

same_path = json.loads(same_result.stdout)["graph_path"]
assert same_path["found"] is True
assert same_path["path_length"] == 0
assert len(same_path["nodes"]) == 1
assert not same_path["edges"]

# Existing endpoints with no directed route.
no_path_result = subprocess.run(
    command + [
        "--graph-path-from", "memora_test::Base",
        "--graph-path-to", "memora_test::Component",
    ],
    cwd=root, capture_output=True, text=True,
)

assert no_path_result.returncode == 0, (
    no_path_result.stdout + no_path_result.stderr
)

no_path = json.loads(no_path_result.stdout)["graph_path"]
assert no_path["found"] is False
assert no_path["status"] == "no_path"

# Missing destination endpoint.
missing_path_result = subprocess.run(
    command + [
        "--graph-path-from", "memora_test::Derived",
        "--graph-path-to", "memora_test::DefinitelyMissingType",
    ],
    cwd=root, capture_output=True, text=True,
)

assert missing_path_result.returncode == 0, (
    missing_path_result.stdout + missing_path_result.stderr
)

missing_path = json.loads(missing_path_result.stdout)["graph_path"]
assert missing_path["found"] is False
assert missing_path["status"] == "endpoint_not_found"
assert missing_path["source_found"] is True
assert missing_path["target_found"] is False

# Both endpoint arguments are mandatory.
incomplete_result = subprocess.run(
    command + ["--graph-path-from", "memora_test::Derived"],
    cwd=root, capture_output=True, text=True,
)

assert incomplete_result.returncode != 0
assert "must be provided together" in incomplete_result.stderr

print("Dependency graph query and path explanation regression checks passed.")

# Relationship-filtered architecture export regression checks.
supported_relationships = [
    "inherits",
    "contains",
    "points_to",
    "references",
]

for selected_relationship in supported_relationships:
    with tempfile.TemporaryDirectory() as temporary_directory:
        temporary_directory = Path(temporary_directory)
        json_path = temporary_directory / "filtered-graph.json"
        dot_path = temporary_directory / "filtered-graph.dot"

        result = subprocess.run(
            command + [
                "--graph-namespace", "memora_test",
                "--graph-relationship", selected_relationship,
                "--graph-json-out", str(json_path),
                "--graph-dot-out", str(dot_path),
            ],
            cwd=root,
            capture_output=True,
            text=True,
        )

        assert result.returncode == 0, (
            result.stdout + result.stderr
        )

        # Analyzer output remains complete and unfiltered.
        complete_data = json.loads(result.stdout)
        complete_edges = complete_data.get("type_dependencies", [])

        graph = json.loads(json_path.read_text())
        dot = dot_path.read_text()

        assert graph["namespace_filter"] == "memora_test"
        assert graph["filtered"] is True
        assert graph["relationship_filter"] == selected_relationship

        nodes = graph["nodes"]
        edges = graph["edges"]
        node_ids = {node["id"] for node in nodes}

        assert nodes, "Relationship export unexpectedly removed all nodes"

        for edge in edges:
            assert edge["relationship"] == selected_relationship, (
                f"Unexpected relationship in export: {edge}"
            )
            assert edge["source"] in node_ids
            assert edge["target"] in node_ids

        expected_edges = [
            edge for edge in complete_edges
            if edge.get("relationship") == selected_relationship
            and edge.get("source_type_id") in node_ids
            and edge.get("target_type_id") in node_ids
        ]

        assert len(edges) == len(expected_edges), (
            f"Incorrect {selected_relationship} edge count: "
            f"{len(edges)} != {len(expected_edges)}"
        )

        assert graph["edge_count"] == len(edges)
        assert dot.startswith("digraph MemoraArchitecture {")
        assert dot.rstrip().endswith("}")

        for edge in edges:
            assert f'label="{selected_relationship}"' in dot

        # Nodes must remain available even when only one edge type is selected.
        assert len(nodes) > 0

# "all" must preserve every edge in the namespace-filtered graph.
with tempfile.TemporaryDirectory() as temporary_directory:
    temporary_directory = Path(temporary_directory)
    json_path = temporary_directory / "all-relationships.json"

    result = subprocess.run(
        command + [
            "--graph-namespace", "memora_test",
            "--graph-relationship", "all",
            "--graph-json-out", str(json_path),
        ],
        cwd=root,
        capture_output=True,
        text=True,
    )

    assert result.returncode == 0, result.stdout + result.stderr

    graph = json.loads(json_path.read_text())
    assert graph["relationship_filter"] == "all"

    assert all(
        edge["source"] in {node["id"] for node in graph["nodes"]}
        and edge["target"] in {node["id"] for node in graph["nodes"]}
        for edge in graph["edges"]
    )

# Invalid relationship names must be rejected.
with tempfile.TemporaryDirectory() as temporary_directory:
    json_path = Path(temporary_directory) / "invalid.json"

    result = subprocess.run(
        command + [
            "--graph-relationship", "invalid_relation",
            "--graph-json-out", str(json_path),
        ],
        cwd=root,
        capture_output=True,
        text=True,
    )

    assert result.returncode != 0
    assert "unsupported graph relationship" in result.stderr

# Relationship filtering without an export destination must be rejected.
result = subprocess.run(
    command + ["--graph-relationship", "inherits"],
    cwd=root,
    capture_output=True,
    text=True,
)

assert result.returncode != 0
assert "--graph-json-out" in result.stderr or "--graph-dot-out" in result.stderr

print("Relationship-filtered JSON and DOT export regression checks passed.")

# Root-based dependency traversal regression checks.
def run_root_export(root_name, depth, direction, relationship="all"):
    with tempfile.TemporaryDirectory() as temporary_directory:
        json_path = Path(temporary_directory) / "root-graph.json"
        dot_path = Path(temporary_directory) / "root-graph.dot"

        arguments = command + [
            "--graph-root", root_name,
            "--graph-depth", str(depth),
            "--graph-direction", direction,
            "--graph-relationship", relationship,
            "--graph-json-out", str(json_path),
            "--graph-dot-out", str(dot_path),
        ]

        result = subprocess.run(
            arguments,
            cwd=root,
            capture_output=True,
            text=True,
        )

        assert result.returncode == 0, result.stdout + result.stderr

        graph = json.loads(json_path.read_text())
        dot = dot_path.read_text()

        assert graph["root_filter"] == root_name
        assert graph["depth_limit"] == depth
        assert graph["direction_filter"] == direction
        assert graph["relationship_filter"] == relationship

        node_ids = {node["id"] for node in graph["nodes"]}
        node_names = {node["name"] for node in graph["nodes"]}

        assert root_name in node_names, "Root missing from exported graph"

        for edge in graph["edges"]:
            assert edge["source"] in node_ids
            assert edge["target"] in node_ids
            if relationship != "all":
                assert edge["relationship"] == relationship

        assert graph["node_count"] == len(graph["nodes"])
        assert graph["edge_count"] == len(graph["edges"])
        assert dot.startswith("digraph MemoraArchitecture {")
        assert dot.rstrip().endswith("}")

        return graph


# Depth zero must export the root alone.
depth_zero = run_root_export(
    "memora_test::Derived", 0, "both"
)
assert len(depth_zero["nodes"]) == 1
assert depth_zero["edges"] == []

# Depth one must include the root and immediate neighbors only.
depth_one = run_root_export(
    "memora_test::Derived", 1, "both"
)
assert len(depth_one["nodes"]) >= 1
assert len(depth_one["nodes"]) >= len(depth_zero["nodes"])

# Verify each traversal direction is accepted and produces a valid graph.
outgoing_graph = run_root_export(
    "memora_test::Derived", 2, "outgoing"
)
incoming_graph = run_root_export(
    "memora_test::Derived", 2, "incoming"
)

assert "memora_test::Derived" in {
    node["name"] for node in outgoing_graph["nodes"]
}
assert "memora_test::Derived" in {
    node["name"] for node in incoming_graph["nodes"]
}

# Root traversal must respect relationship filtering.
inheritance_graph = run_root_export(
    "memora_test::Derived", 3, "both", "inherits"
)
assert all(
    edge["relationship"] == "inherits"
    for edge in inheritance_graph["edges"]
)

# Missing roots must fail clearly.
missing_root = subprocess.run(
    command + [
        "--graph-root", "memora_test::DefinitelyMissingType",
        "--graph-json-out", "/tmp/memora-missing-root.json",
    ],
    cwd=root,
    capture_output=True,
    text=True,
)

assert missing_root.returncode != 0
assert "graph root type not found" in missing_root.stderr

# Direction and depth options require a root.
for extra_arguments in (
    ["--graph-depth", "2"],
    ["--graph-direction", "incoming"],
):
    result = subprocess.run(
        command + extra_arguments + [
            "--graph-json-out", "/tmp/memora-invalid-root-options.json",
        ],
        cwd=root,
        capture_output=True,
        text=True,
    )
    assert result.returncode != 0

# Invalid depth and direction must be rejected.
for option, value in (
    ("--graph-depth", "-1"),
    ("--graph-depth", "abc"),
    ("--graph-direction", "sideways"),
):
    result = subprocess.run(
        command + [
            "--graph-root", "memora_test::Derived",
            option, value,
            "--graph-json-out", "/tmp/memora-invalid-traversal.json",
        ],
        cwd=root,
        capture_output=True,
        text=True,
    )
    assert result.returncode != 0

print("Root-based dependency traversal regression checks passed.")
