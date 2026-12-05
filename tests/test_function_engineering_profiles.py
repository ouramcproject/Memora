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
    raise SystemExit("Analyzer failed:\n" + result.stderr)

data = json.loads(result.stdout)
report = data.get("function_engineering_profiles")

assert isinstance(report, dict), "Missing engineering profiles"
assert report.get("schema_version") == "1.0"
assert report.get("evidence") == "static_ast"
assert report.get("runtime_confirmed") is False

profiles = report.get("profiles")
assert isinstance(profiles, list) and profiles

by_name = {
    item["function"].split("::")[-1]: item
    for item in profiles
}

for name in ("recursiveWorker", "memoryWorker", "nestedWorker", "main"):
    assert name in by_name, f"Missing profile for {name}"

recursive = by_name["recursiveWorker"]
assert recursive["execution"]["is_recursive"] is True
assert recursive["execution"]["available"] is True
assert "recursive_call_structure" in recursive["risk_flags"]

memory = by_name["memoryWorker"]
assert memory["memory"]["available"] is True
assert memory["memory"]["allocation_count"] >= 1
assert memory["memory"]["release_count"] >= 1
assert memory["complexity"]["loop_count"] == 1

nested = by_name["nestedWorker"]
assert nested["complexity"]["maximum_loop_nesting_depth"] == 2
assert nested["risk_level"] in ("medium", "high")
assert "nested_loop_structure" in nested["risk_flags"]

for item in profiles:
    assert item["evidence"] == "static_ast"
    assert item["runtime_confirmed"] is False
    assert set(item["availability"]) == {
        "execution", "complexity", "memory"
    }
    assert item["risk_level"] in ("low", "medium", "high")

metrics = report["metrics"]
assert metrics["profile_count"] == len(profiles)
assert (
    metrics["high_risk_profile_count"]
    + metrics["medium_risk_profile_count"]
    + metrics["low_risk_profile_count"]
    == len(profiles)
)

print("Function engineering profile tests passed.")
