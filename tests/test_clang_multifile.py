import json
import subprocess
import sys

analyzer = sys.argv[1]
sources = sys.argv[2:]

result = subprocess.run(
    [analyzer, *sources],
    capture_output=True,
    text=True
)

if result.returncode != 0:
    print("Multi-file analysis failed:")
    print(result.stderr)
    sys.exit(1)

try:
    data = json.loads(result.stdout)
except json.JSONDecodeError as error:
    print("Invalid JSON:", error)
    print(result.stdout)
    sys.exit(1)

records = [item["name"] for item in data["records"]]
fields = [item["name"] for item in data["fields"]]
functions = [item["name"] for item in data["functions"]]
namespaces = [item["qualified_name"] for item in data["namespaces"]]

assert "shared::SharedPacket" in records
assert "shared::SharedService" in records

assert "id" in fields
assert "value" in fields

assert "first_unit" in functions
assert "second_unit" in functions

# The shared header must not produce duplicate record declarations.
assert records.count("shared::SharedPacket") == 1
assert records.count("shared::SharedService") == 1

# The shared namespace must appear only once across translation units.
assert namespaces.count("shared") == 1

# Preserve both the declaration and definition of the shared method.
ping = [
    item for item in data["functions"]
    if item["name"] == "shared::SharedService::ping"
]
assert len(ping) == 2
assert sorted(item["is_definition"] for item in ping) == [False, True]

print("Memora Multi-file Analyzer Tests: PASSED")
print("Records:", len(records))
print("Fields:", len(fields))
print("Functions:", len(functions))
