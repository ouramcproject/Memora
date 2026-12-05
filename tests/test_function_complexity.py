import json
import subprocess
import sys

analyzer, fixture = sys.argv[1], sys.argv[2]

result = subprocess.run(
    [analyzer, fixture],
    capture_output=True,
    text=True
)

if result.returncode != 0:
    raise SystemExit(
        "Analyzer failed:\n" + result.stderr
    )

data = json.loads(result.stdout)
entries = data.get("function_complexity")

assert isinstance(entries, list), "Missing function_complexity array"

by_name = {}
for entry in entries:
    by_name[entry["function"].split("::")[-1]] = entry

for required in ("linearLoop", "nestedLoops", "rangeLoop", "branching"):
    assert required in by_name, f"Missing function metrics: {required}"

linear = by_name["linearLoop"]
assert linear["loop_count"] == 1
assert linear["for_loop_count"] == 1
assert linear["maximum_loop_nesting_depth"] == 1
assert linear["loop_pattern"] == "single_level_loop_pattern"

nested = by_name["nestedLoops"]
assert nested["loop_count"] == 2
assert nested["for_loop_count"] == 1
assert nested["while_loop_count"] == 1
assert nested["maximum_loop_nesting_depth"] == 2
assert nested["loop_pattern"] == "nested_loop_pattern"

range_loop = by_name["rangeLoop"]
assert range_loop["loop_count"] == 1
assert range_loop["range_for_loop_count"] == 1
assert range_loop["maximum_loop_nesting_depth"] == 1

branching = by_name["branching"]
assert branching["if_statement_count"] == 1
assert branching["switch_statement_count"] == 1
assert branching["conditional_operator_count"] == 1
assert branching["case_label_count"] == 2
assert branching["default_label_count"] == 1

for entry in entries:
    assert entry["evidence"] == "static_ast"
    assert entry["runtime_confirmed"] is False
    assert "complexity_limitation" in entry

print("Function complexity analysis tests passed.")
