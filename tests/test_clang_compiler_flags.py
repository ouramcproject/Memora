import json
import pathlib
import shlex
import subprocess
import sys
import tempfile

analyzer = sys.argv[1]
source = pathlib.Path(sys.argv[2]).resolve()


def run_analyzer(arguments):
    result = subprocess.run(
        [analyzer, *arguments, str(source)],
        capture_output=True,
        text=True
    )

    if result.returncode != 0:
        print("Analyzer failed:")
        print(result.stderr)
        sys.exit(1)

    try:
        return json.loads(result.stdout)
    except json.JSONDecodeError as error:
        print("Invalid analyzer JSON:", error)
        print(result.stdout)
        sys.exit(1)


def assert_compiler_configuration(data):
    configurations = data.get("compiler_configurations", [])

    assert len(configurations) == 1, configurations

    configuration = configurations[0]

    assert configuration["language_standard"] == "c++17"
    assert configuration["is_cpp"]
    assert configuration["target_triple"]
    assert configuration["pointer_width_bits"] > 0


# Without the compilation database, the fallback branch should be active.
default_data = run_analyzer([])
assert_compiler_configuration(default_data)
default_functions = [
    item["name"] for item in default_data["functions"]
]

assert "default_build" in default_functions
assert "configured_build" not in default_functions

# Create a temporary compilation database with a project-specific macro.
with tempfile.TemporaryDirectory(prefix="memora-compdb-") as temp_dir:
    database_dir = pathlib.Path(temp_dir)

    command = (
        "clang++ -std=c++17 -DMEMORA_CONFIGURED_FLAG=1 -c "
        + shlex.quote(str(source))
    )

    database = [
        {
            "directory": str(source.parent),
            "command": command,
            "file": str(source)
        }
    ]

    (database_dir / "compile_commands.json").write_text(
        json.dumps(database, indent=2)
    )

    configured_data = run_analyzer([
        "--compdb",
        str(database_dir)
    ])

    assert_compiler_configuration(configured_data)

configured_functions = [
    item["name"] for item in configured_data["functions"]
]

assert "configured_build" in configured_functions
assert "default_build" not in configured_functions


# Project mode: resolve a relative source path using the command's Directory.
with tempfile.TemporaryDirectory(prefix="memora-relative-compdb-") as temp_dir:
    project = pathlib.Path(temp_dir) / "project"
    source_dir = project / "src"
    build_dir = project / "build"

    source_dir.mkdir(parents=True)
    build_dir.mkdir()

    relative_source = source_dir / "relative.cpp"
    relative_source.write_text(source.read_text())

    relative_database = [{
        "directory": str(project),
        "command": (
            "clang++ -std=c++17 -DMEMORA_CONFIGURED_FLAG=1 -c "
            "src/relative.cpp"
        ),
        "file": "src/relative.cpp"
    }]

    (build_dir / "compile_commands.json").write_text(
        json.dumps(relative_database, indent=2)
    )

    relative_data = run_analyzer([
        "--project", str(project),
        "--compdb", str(build_dir)
    ])

    relative_functions = [
        item["name"] for item in relative_data["functions"]
    ]

    assert "configured_build" in relative_functions, relative_functions
    assert "default_build" not in relative_functions, relative_functions

print("Memora relative project compilation database test: PASSED")

print("Memora Compiler Flags Tests: PASSED")
print("Compilation database macro was respected.")
