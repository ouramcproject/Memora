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


# Without the compilation database, the fallback branch should be active.
default_data = run_analyzer([])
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

configured_functions = [
    item["name"] for item in configured_data["functions"]
]

assert "configured_build" in configured_functions
assert "default_build" not in configured_functions

print("Memora Compiler Flags Tests: PASSED")
print("Compilation database macro was respected.")
