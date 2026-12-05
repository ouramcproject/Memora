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
assert "call_graph" in data

edges = data["call_graph"]
assert isinstance(edges, list)

pairs = {
    (edge["caller"], edge["callee"])
    for edge in edges
}

assert ("transform", "calculate") in pairs
assert ("main", "transform") in pairs
assert ("main", "calculate") in pairs

for edge in edges:
    assert edge["caller"]
    assert edge["callee"]
    assert edge["evidence"] == "static_ast"
    assert edge["runtime_confirmed"] is False
    assert edge["line"] > 0
    assert edge["column"] > 0

print("Static function call graph tests passed.")
