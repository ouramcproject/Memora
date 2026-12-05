#!/usr/bin/env python3
import json
import subprocess
import sys
from pathlib import Path

analyzer = str(Path(sys.argv[1]).resolve())
fixture = str(Path(sys.argv[2]).resolve())

result = subprocess.run(
    [analyzer, fixture],
    capture_output=True,
    text=True,
    check=True,
)

data = json.loads(result.stdout)
graph = data["function_call_graph"]
recursion = graph["recursion"]
metrics = graph["metrics"]

assert recursion["evidence"] == "static_ast"
assert recursion["runtime_confirmed"] is False
assert recursion["algorithm"] == "tarjan_strongly_connected_components"

components = recursion["components"]
component_by_kind = {item["kind"]: item for item in components}

assert "direct_recursion" in component_by_kind
assert "mutual_recursion" in component_by_kind

direct = component_by_kind["direct_recursion"]
mutual = component_by_kind["mutual_recursion"]

assert direct["functions"] == ["directRecursive"]
assert set(mutual["functions"]) == {"mutualFirst", "mutualSecond"}

assert metrics["recursive_function_count"] == 3
assert metrics["recursive_component_count"] == 2
assert metrics["direct_recursive_function_count"] == 1
assert metrics["direct_recursive_call_count"] >= 1
assert metrics["mutual_recursive_component_count"] == 1

nodes = {node["id"]: node for node in graph["nodes"]}
assert nodes["directRecursive"]["is_recursive"] is True
assert nodes["mutualFirst"]["is_recursive"] is True
assert nodes["mutualSecond"]["is_recursive"] is True
assert nodes["main"]["is_recursive"] is False

for function in ("directRecursive", "mutualFirst", "mutualSecond"):
    assert "recursion_component" in nodes[function]

assert graph["integrity"]["valid"] is True
assert graph["integrity"]["dangling_edges"] == 0

print("Recursion analysis tests passed.")
