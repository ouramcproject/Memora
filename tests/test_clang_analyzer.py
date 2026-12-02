import json
import subprocess
import sys

analyzer = sys.argv[1]
fixture = sys.argv[2]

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
    print("Invalid JSON output:", error)
    print(result.stdout)
    sys.exit(1)

assert data["clang_ast_analysis"] is True

records = {item["name"]: item["kind"] for item in data["records"]}
fields = {item["name"] for item in data["fields"]}
functions = {item["name"] for item in data["functions"]}
variables = {item["name"]: item for item in data["variables"]}

assert records["Student"] == "struct"
assert records["Engine"] == "class"

student_record = next(
    item for item in data["records"] if item["name"] == "Student"
)

assert student_record["size_bytes"] == 16
assert student_record["alignment_bytes"] == 8

student_fields = {
    item["name"]: item
    for item in data["fields"]
    if item["parent"] == "Student"
}

assert student_fields["id"]["offset_bytes"] == 0
assert student_fields["grade"]["offset_bytes"] == 4
assert student_fields["marks"]["offset_bytes"] == 8

# A3: compiler-derived bit-field layout
bitflags_record = next(
    item for item in data["records"] if item["name"] == "BitFlags"
)

assert bitflags_record["size_bytes"] == 4
assert bitflags_record["alignment_bytes"] == 4

bitflags_fields = {
    item["name"]: item
    for item in data["fields"]
    if item["parent"] == "BitFlags"
}

assert bitflags_fields["ready"]["is_bitfield"] is True
assert bitflags_fields["ready"]["bit_width"] == 1
assert bitflags_fields["ready"]["offset_bits"] == 0

assert bitflags_fields["mode"]["is_bitfield"] is True
assert bitflags_fields["mode"]["bit_width"] == 3
assert bitflags_fields["mode"]["offset_bits"] == 1

assert bitflags_fields["marker"]["is_bitfield"] is False
assert bitflags_fields["marker"]["offset_bytes"] == 1

assert {"id", "grade", "marks", "power"} <= fields

assert {"Engine::start", "calculate", "main"} <= functions

assert {"globalCount", "localValue", "student", "engine",
        "number", "pointer"} <= variables.keys()

assert variables["pointer"]["is_pointer"] is True

# A2: namespaces and inheritance
namespace_names = {
    item["qualified_name"] for item in data["namespaces"]
}
assert "demo" in namespace_names
assert "demo::inner" in namespace_names

inheritance = {
    (item["derived_class"], item["base_class"])
    for item in data["inheritance"]
}
assert ("demo::Derived", "class demo::Base") in inheritance or any(
    derived == "demo::Derived" and "Base" in base
    for derived, base in inheritance
)
assert any(
    derived == "demo::Combined" and "Base" in base
    for derived, base in inheritance
)
assert any(
    derived == "demo::Combined" and "MultipleBase" in base
    for derived, base in inheritance
)

# A2 Stage 2: constructors, destructors and virtual methods
assert any(item["is_constructor"] for item in data["functions"])
assert any(item["is_destructor"] for item in data["functions"])
assert any(
    item["is_virtual"] and item["is_pure_virtual"]
    for item in data["functions"]
)

# Template declarations and their parameters
templates = {item["name"]: item for item in data["templates"]}

assert "demo::Buffer" in templates
assert "demo::identity" in templates

buffer_parameters = {
    item["name"]: item["kind"]
    for item in templates["demo::Buffer"]["parameters"]
}

assert buffer_parameters["T"] == "type"
assert buffer_parameters["Size"] == "non_type"

identity_parameters = templates["demo::identity"]["parameters"]
assert identity_parameters[0]["name"] == "T"
assert identity_parameters[0]["kind"] == "type"

for collection in ("records", "fields", "functions", "variables"):
    for item in data[collection]:
        assert item["location"]["file"]
        assert item["location"]["line"] > 0

print("Memora Clang Analyzer Tests: PASSED")
print("Records:", len(data["records"]))
print("Fields:", len(data["fields"]))
print("Functions:", len(data["functions"]))
print("Variables:", len(data["variables"]))
