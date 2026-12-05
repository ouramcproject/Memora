import json
import subprocess
import sys

analyzer, fixture = sys.argv[1:3]

result = subprocess.run(
    [analyzer, fixture],
    capture_output=True,
    text=True
)

if result.returncode != 0:
    print("Analyzer execution failed:")
    print(result.stderr)
    sys.exit(1)

try:
    data = json.loads(result.stdout)
except json.JSONDecodeError as error:
    print("Invalid JSON:", error)
    print(result.stdout)
    sys.exit(1)

events = data.get("pointer_events", [])
relationships = data.get("pointer_relationships", [])
flows = data.get("pointer_call_flows", [])
warnings = data.get("pointer_warnings", [])

assert events, "Pointer events are missing"
assert relationships, "Pointer relationships are missing"
assert flows, "Interprocedural pointer call flows are missing"

event_kinds = {item["kind"] for item in events}

assert "pointer_declaration" in event_kinds
assert "pointer_parameter" in event_kinds
assert "reference_parameter" in event_kinds
assert "pointer_assignment" in event_kinds
assert "dereference" in event_kinds
assert "address_of" in event_kinds

callee_names = {item["callee"] for item in flows}
assert "modify_value" in callee_names
assert "modify_reference" in callee_names

assert any(
    item["parameter"] == "value"
    and item["passing_mode"] == "pointer"
    and item["possible_caller_memory_modification"] is True
    for item in flows
)

assert any(
    item["parameter"] == "value"
    and item["passing_mode"] == "reference"
    and item["possible_caller_memory_modification"] is True
    for item in flows
)

assert all(
    item["evidence"] == "static_ast"
    and item["runtime_confirmed"] is False
    and item["ownership_transfer"] == "unknown"
    for item in flows
)

assert any(
    item["relationship"] == "argument_to_parameter"
    for item in relationships
)

assert any(
    item["kind"] == "returns_address_of_local"
    and item["variable"] == "local"
    for item in warnings
), "Expected local-address return warning"

assert all(
    item["evidence"] == "static_ast"
    and item["runtime_confirmed"] is False
    for item in warnings
)

print("Memora Interprocedural Pointer Analysis Tests: PASSED")
print("Pointer events:", len(events))
print("Pointer relationships:", len(relationships))
print("Pointer call flows:", len(flows))
print("Pointer warnings:", len(warnings))
