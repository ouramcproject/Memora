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

assert any(
    item["relationship"] == "returns_pointer_to"
    and item["source"] == "invalid_local_return"
    and item["target"] == "local"
    for item in relationships
), "Expected explicit pointer-return relationship"

profiles = data.get(
    "function_engineering_profiles", {}
).get("profiles", [])

local_return_profile = next(
    (
        item for item in profiles
        if item.get("function") == "invalid_local_return"
    ),
    None
)

assert local_return_profile is not None, (
    "Missing engineering profile for invalid_local_return"
)

assert local_return_profile.get("risk_level") == "high", (
    "A high-confidence return-of-local warning must produce high risk; "
    f"got {local_return_profile.get('risk_level')}"
)

pointer_profile = local_return_profile.get("pointer_analysis", {})

assert pointer_profile.get("high_confidence_warning_count", 0) >= 1, (
    "Expected high-confidence pointer warning in function profile"
)

assert (
    "high_confidence_pointer_lifetime_warning"
    in local_return_profile.get("risk_flags", [])
), "Expected pointer lifetime risk flag"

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
