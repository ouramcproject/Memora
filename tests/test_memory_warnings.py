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
warnings = data.get("memory_warnings", [])

expected = {
    ("potential_leak", "potential_unreleased_allocation"),
    ("allocator_mismatch", "allocator_mismatch"),
    ("pointer_reassignment", "pointer_reassigned_before_release"),
    ("malloc_deleted_with_delete", "allocator_mismatch"),
    ("new_array_deleted_with_delete", "allocator_mismatch"),
    ("new_deleted_with_delete_array", "allocator_mismatch"),
    ("calloc_deleted_with_delete", "allocator_mismatch"),
    ("new_array_freed_with_free", "allocator_mismatch"),
    ("double_free", "double_release"),
    ("double_delete", "double_release"),
    ("double_delete_array", "double_release"),
}

actual = {
    (warning.get("function"), warning.get("kind"))
    for warning in warnings
}

missing = expected - actual
assert not missing, (
    f"Missing expected memory warnings: {missing}\n"
    f"Actual warnings: {json.dumps(warnings, indent=2)}"
)

for warning in warnings:
    assert warning.get("evidence") == "static_ast", warning

assert not any(
    warning.get("function") == "safe_realloc"
    for warning in warnings
), "A normal malloc/realloc/free sequence should not produce a warning."

assert not any(
    warning.get("function") == "free_with_explicit_cast"
    for warning in warnings
), "free() through an explicit cast should release the tracked allocation."

# Valid allocator/deallocator combinations must not produce warnings.
safe_functions = {
    "safe_realloc",
    "free_with_explicit_cast",
    "safe_new_delete",
    "safe_new_array_delete",
    "safe_calloc_free",
}

unexpected_safe_warnings = [
    warning for warning in warnings
    if warning.get("function") in safe_functions
]

assert not unexpected_safe_warnings, (
    "Valid allocation/release sequences produced warnings: "
    + json.dumps(unexpected_safe_warnings, indent=2)
)

for function in ("allocator_mismatch",
                 "malloc_deleted_with_delete",
                 "new_array_deleted_with_delete"):
    assert not any(
        warning.get("function") == function
        and warning.get("kind") == "potential_unreleased_allocation"
        for warning in warnings
    ), f"{function} should report the allocator mismatch, not a duplicate leak warning."


# Diagnostics must identify the earlier operation responsible for a finding.
for warning in warnings:
    if warning.get("kind") in {
        "allocator_mismatch",
        "double_release",
        "pointer_reassigned_before_release",
    }:
        assert warning.get("location"), (
            f"Missing primary source location: {warning}"
        )
        assert warning.get("related_location"), (
            f"Missing related source location: {warning}"
        )


# Every warning must provide actionable, explicitly static-analysis guidance.
for warning in warnings:
    assert warning.get("runtime_confirmed") is False, warning
    assert warning.get("confidence") in {"low", "medium", "high"}, warning
    assert warning.get("explanation"), warning
    assert warning.get("recommendation"), warning
    assert warning.get("analysis_limitation"), warning
    assert warning.get("evidence") == "static_ast", warning

print("Memory warning regression tests passed.")
for function, kind in sorted(expected):
    print(f"  {function}: {kind}")
