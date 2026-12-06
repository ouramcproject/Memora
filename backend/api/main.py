from __future__ import annotations

import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import time
import threading
from pathlib import Path, PurePosixPath

from fastapi import FastAPI, HTTPException
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field

RUNNER_IMAGE = os.getenv("MEMORA_RUNNER_IMAGE", "memora-cpp-runner:latest")
DOCKER = os.getenv("MEMORA_DOCKER", "docker")

MAX_FILES = 32
MAX_SOURCE_BYTES = 256 * 1024
MAX_STDIN_BYTES = 32 * 1024
MAX_OUTPUT_CHARS = 48_000
MAX_REQUEST_BODY_BYTES = 2 * 1024 * 1024
MAX_CONCURRENT_RUNNERS = 2
MAX_ANALYSIS_FILES = 64
MAX_ANALYSIS_SOURCE_BYTES = 1024 * 1024
MAX_ANALYSIS_OUTPUT_BYTES = 32 * 1024 * 1024
MAX_ANALYSIS_TIMEOUT_SECONDS = 30
MAX_COMPILATION_DATABASE_BYTES = 512 * 1024
ANALYSIS_SLOTS = threading.BoundedSemaphore(1)
ANALYZER_BINARY = Path(__file__).resolve().parents[2] / "build" / "memora_analyze"
RUNNER_SLOTS = threading.BoundedSemaphore(MAX_CONCURRENT_RUNNERS)
STDOUT_TRUNCATION_MARKER = "MEMORA_OUTPUT_TRUNCATED_STDOUT"
STDERR_TRUNCATION_MARKER = "MEMORA_OUTPUT_TRUNCATED_STDERR"


def clean_limited_output(value: str, marker: str) -> tuple[str, bool]:
    truncated = marker in value or len(value) > MAX_OUTPUT_CHARS
    value = value.replace(marker, "")
    return value[:MAX_OUTPUT_CHARS], truncated

ALLOWED_EXTENSIONS = {
    ".c", ".cpp", ".cc", ".cxx", ".h", ".hpp", ".hh", ".hxx"
}



class RequestBodyLimitMiddleware:
    """Reject oversized compile requests before JSON parsing."""

    def __init__(self, app, max_body_bytes: int):
        self.app = app
        self.max_body_bytes = max_body_bytes

    async def __call__(self, scope, receive, send):
        if not (
            scope["type"] == "http"
            and scope.get("method") == "POST"
            and scope.get("path") in {"/api/compile-run", "/api/analyze-project"}
        ):
            await self.app(scope, receive, send)
            return

        headers = dict(scope.get("headers", []))
        content_length = headers.get(b"content-length")

        if content_length:
            try:
                if int(content_length) > self.max_body_bytes:
                    await self.reject(send)
                    return
            except ValueError:
                pass

        chunks = []
        total = 0

        while True:
            message = await receive()

            if message["type"] == "http.disconnect":
                return

            if message["type"] != "http.request":
                continue

            chunk = message.get("body", b"")
            total += len(chunk)

            if total > self.max_body_bytes:
                await self.reject(send)
                return

            chunks.append(chunk)

            if not message.get("more_body", False):
                break

        body = b"".join(chunks)
        replayed = False

        async def replay_receive():
            nonlocal replayed
            if not replayed:
                replayed = True
                return {
                    "type": "http.request",
                    "body": body,
                    "more_body": False,
                }
            return await receive()

        await self.app(scope, replay_receive, send)

    @staticmethod
    async def reject(send):
        body = b'{"detail":"Request body exceeds the 2 MiB limit."}'
        await send({
            "type": "http.response.start",
            "status": 413,
            "headers": [
                (b"content-type", b"application/json"),
                (b"content-length", str(len(body)).encode("ascii")),
            ],
        })
        await send({
            "type": "http.response.body",
            "body": body,
        })





app = FastAPI(title="Memora C++ Runner API", version="1.1.0")

allowed_origins = os.getenv(
    "MEMORA_ALLOWED_ORIGINS",
    "https://ouramcproject.github.io,http://localhost:5500,http://127.0.0.1:5500,http://localhost:8000,http://127.0.0.1:8000",
).split(",")

app.add_middleware(
    CORSMiddleware,
    allow_origins=[origin.strip() for origin in allowed_origins if origin.strip()],
    allow_credentials=False,
    allow_methods=["GET", "POST"],
    allow_headers=["Content-Type"],
)

app.add_middleware(
    RequestBodyLimitMiddleware,
    max_body_bytes=MAX_REQUEST_BODY_BYTES,
)


class SourceFile(BaseModel):
    name: str = Field(min_length=1, max_length=180)
    content: str = Field(max_length=MAX_SOURCE_BYTES)


class CompileRequest(BaseModel):
    files: list[SourceFile] = Field(min_length=1, max_length=MAX_FILES)
    stdin: str = Field(default="", max_length=MAX_STDIN_BYTES)


class AnalysisSourceFile(BaseModel):
    name: str = Field(min_length=1, max_length=180)
    content: str = Field(max_length=MAX_ANALYSIS_SOURCE_BYTES)


class ProjectAnalysisRequest(BaseModel):
    files: list[AnalysisSourceFile] = Field(
        min_length=1,
        max_length=MAX_ANALYSIS_FILES,
    )
    compile_commands: str | None = Field(
        default=None,
        max_length=MAX_COMPILATION_DATABASE_BYTES,
    )


class CompileResponse(BaseModel):
    compile_success: bool
    exit_code: int | None
    stdout: str
    stderr: str
    timed_out: bool = False
    timeout_phase: str | None = None
    wall_time_ms: float
    output_truncated: bool = False


def validate_name(name: str) -> PurePosixPath:
    # Validate the original string before PurePosixPath normalizes it.
    if "\\" in name or "\x00" in name:
        raise HTTPException(400, f"Invalid source path: {name}")

    raw_parts = name.split("/")
    if any(part in ("", ".", "..") for part in raw_parts):
        raise HTTPException(400, f"Invalid source path: {name}")

    path = PurePosixPath(name)

    if path.is_absolute():
        raise HTTPException(400, f"Invalid source path: {name}")

    if not path.parts or path.suffix.lower() not in ALLOWED_EXTENSIONS:
        raise HTTPException(400, f"Unsupported source file: {name}")

    if any(not re.fullmatch(r"[A-Za-z0-9_.-]+", part) for part in path.parts):
        raise HTTPException(400, f"Unsafe source path: {name}")

    return path


def _compilation_database_for_workspace(
    raw_database: str,
    validated_files: list[tuple[AnalysisSourceFile, PurePosixPath]],
    workspace: Path,
) -> tuple[Path, int, int]:
    """Rebase a user's compile_commands.json and add safe fallback entries.

    Existing compiler arguments are retained for files that can be matched to
    uploaded sources. Unmatched uploaded translation units receive a C++17/C
    fallback command so a partial database cannot silently hide project files.
    """
    try:
        entries = json.loads(raw_database)
    except (ValueError, TypeError) as exc:
        raise HTTPException(400, "compile_commands.json is not valid JSON.") from exc

    if not isinstance(entries, list) or len(entries) > MAX_ANALYSIS_FILES * 4:
        raise HTTPException(400, "compile_commands.json must be an array with at most 256 entries.")

    source_files = [
        relative for _, relative in validated_files
        if relative.suffix.lower() in {".c", ".cc", ".cpp", ".cxx"}
    ]
    workspace = workspace.resolve()
    project_root = workspace / source_files[0].parts[0] if len(source_files[0].parts) > 1 else workspace
    project_root.mkdir(parents=True, exist_ok=True)
    mapped_entries: list[dict] = []
    covered: set[str] = set()
    include_dirs = {project_root}

    for _, relative in validated_files:
        if relative.parent != PurePosixPath(".") and relative.parent.name.lower() == "include":
            include_dirs.add((workspace / Path(*relative.parent.parts)).resolve())

    for entry in entries:
        if not isinstance(entry, dict):
            continue
        filename = entry.get("file")
        directory = entry.get("directory", "")
        if not isinstance(filename, str) or not isinstance(directory, str):
            continue

        old_file = Path(filename)
        old_directory = Path(directory) if directory else Path(".")
        if not old_file.is_absolute():
            old_file = old_directory / old_file
        old_file = Path(os.path.normpath(str(old_file)))

        matched = None
        old_root = None
        for relative in source_files:
            suffix_parts = relative.parts[1:] if len(relative.parts) > 1 else relative.parts
            file_parts = old_file.parts
            if len(file_parts) >= len(suffix_parts) and tuple(file_parts[-len(suffix_parts):]) == suffix_parts:
                matched = relative
                old_root = old_file
                for _ in suffix_parts:
                    old_root = old_root.parent
                break

        if matched is None:
            continue

        command_args = entry.get("arguments")
        if isinstance(command_args, list) and all(isinstance(arg, str) for arg in command_args):
            arguments = list(command_args)
        elif isinstance(entry.get("command"), str):
            try:
                arguments = shlex.split(entry["command"])
            except ValueError:
                continue
        else:
            continue

        old_root_text = str(old_root) if old_root else ""
        rebased_args = []
        for argument in arguments:
            if old_root_text and old_root_text in argument:
                argument = argument.replace(old_root_text, str(project_root))
            rebased_args.append(argument)

        old_dir = Path(directory) if directory else old_file.parent
        if not old_dir.is_absolute():
            old_dir = (old_file.parent / old_dir).resolve()
        try:
            relative_dir = old_dir.relative_to(old_root) if old_root else Path(".")
        except ValueError:
            relative_dir = Path(".")
        new_directory = project_root / relative_dir
        new_directory.mkdir(parents=True, exist_ok=True)

        destination = (workspace / Path(*matched.parts)).resolve()
        rebased_args = [
            str(destination) if arg == filename else arg
            for arg in rebased_args
        ]
        if not any(arg == str(destination) for arg in rebased_args):
            rebased_args.append(str(destination))

        mapped_entries.append({
            "directory": str(new_directory),
            "file": str(destination),
            "arguments": rebased_args,
        })
        covered.add(matched.as_posix())

    fallback_count = 0
    include_args = []
    for include_dir in sorted(include_dirs, key=str):
        include_args.extend(["-I", str(include_dir)])

    for relative in source_files:
        key = relative.as_posix()
        if key in covered:
            continue
        destination = (workspace / Path(*relative.parts)).resolve()
        compiler = "clang" if relative.suffix.lower() == ".c" else "clang++"
        mapped_entries.append({
            "directory": str(workspace),
            "file": str(destination),
            "arguments": [compiler, "-std=c++17", *include_args, "-c", str(destination)],
        })
        fallback_count += 1

    if not mapped_entries:
        raise HTTPException(400, "No compilation database entries could be matched to uploaded source files.")

    build_dir = workspace / ".memora-build"
    build_dir.mkdir(parents=True, exist_ok=True)
    database_path = build_dir / "compile_commands.json"
    database_path.write_text(json.dumps(mapped_entries, indent=2), encoding="utf-8")
    return build_dir, len(covered), fallback_count


@app.post("/api/analyze-project")
def analyze_project(request: ProjectAnalysisRequest):
    """Run the native Clang AST analyzer; never compile or execute project code."""
    names = [item.name for item in request.files]

    if len(set(names)) != len(names):
        raise HTTPException(400, "Duplicate project file paths are not allowed.")

    validated_files = [
        (item, validate_name(item.name))
        for item in request.files
    ]

    if not any(
        relative.suffix.lower() in {".c", ".cc", ".cpp", ".cxx"}
        for _, relative in validated_files
    ):
        raise HTTPException(
            400,
            "The project must contain at least one C/C++ source file (.c, .cc, .cpp or .cxx).",
        )

    total_bytes = sum(
        len(item.content.encode("utf-8"))
        for item in request.files
    )
    if total_bytes > MAX_ANALYSIS_SOURCE_BYTES:
        raise HTTPException(
            413,
            "Total project source size exceeds the 1 MiB analysis limit.",
        )

    if not ANALYZER_BINARY.is_file():
        raise HTTPException(
            503,
            "The native Clang analyzer is not built. Build it with: cmake --build build -j2",
        )

    if not ANALYSIS_SLOTS.acquire(blocking=False):
        raise HTTPException(
            429,
            "A project analysis is already running. Try again shortly.",
        )

    try:
        with tempfile.TemporaryDirectory(prefix="memora-analysis-") as temporary:
            work = Path(temporary)

            for item, relative in validated_files:
                destination = work.joinpath(*relative.parts)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_text(item.content, encoding="utf-8")

            configured_count = 0
            fallback_count = 0
            command = [str(ANALYZER_BINARY)]
            if request.compile_commands:
                compdb_dir, configured_count, fallback_count = (
                    _compilation_database_for_workspace(
                        request.compile_commands, validated_files, work
                    )
                )
                command.extend(["--compdb", str(compdb_dir)])
            command.extend(["--project", str(work)])

            started = time.monotonic()

            try:
                result = subprocess.run(
                    command,
                    cwd=str(work),
                    capture_output=True,
                    text=True,
                    timeout=MAX_ANALYSIS_TIMEOUT_SECONDS,
                    check=False,
                )
            except subprocess.TimeoutExpired as exc:
                elapsed_ms = (time.monotonic() - started) * 1000
                raise HTTPException(
                    408,
                    f"Clang project analysis exceeded the {MAX_ANALYSIS_TIMEOUT_SECONDS}-second limit "
                    f"({elapsed_ms:.0f} ms elapsed).",
                ) from exc
            except OSError as exc:
                raise HTTPException(
                    503,
                    f"Could not start the native Clang analyzer: {exc}",
                ) from exc

            elapsed_ms = (time.monotonic() - started) * 1000
            stdout = result.stdout or ""
            stderr = result.stderr or ""

            if len(stdout.encode("utf-8", errors="replace")) > MAX_ANALYSIS_OUTPUT_BYTES:
                raise HTTPException(
                    413,
                    "Analyzer report exceeded the 32 MiB output limit.",
                )

            try:
                analysis = json.loads(stdout)
            except (ValueError, TypeError) as exc:
                diagnostic = stderr[-12000:]
                raise HTTPException(
                    422,
                    "Clang did not produce valid analyzer JSON. "
                    + diagnostic,
                ) from exc

            if not isinstance(analysis, dict):
                raise HTTPException(
                    422,
                    "Clang analyzer returned an unexpected JSON structure.",
                )

            return {
                "analysis": analysis,
                "metadata": {
                    "engine": "Memora Clang Frontend",
                    "analysis_mode": "static_ast",
                    "runtime_executed": False,
                    "exit_code": result.returncode,
                    "wall_time_ms": round(elapsed_ms, 2),
                    "source_file_count": len(validated_files),
                    "source_bytes": total_bytes,
                    "diagnostics": stderr[-12000:],
                    "compiler_configuration": (
                        "Uploaded compilation database; unmatched translation units use fallback C++17 flags."
                        if request.compile_commands
                        else "Default C++17 flags; no project compilation database was uploaded."
                    ),
                    "compile_database_used": bool(request.compile_commands),
                    "configured_translation_unit_count": configured_count,
                    "fallback_translation_unit_count": fallback_count,
                },
            }
    finally:
        ANALYSIS_SLOTS.release()


@app.get("/health")
def health():
    docker_available = shutil.which(DOCKER) is not None
    image_ready = False

    if docker_available:
        try:
            check = subprocess.run(
                [DOCKER, "image", "inspect", RUNNER_IMAGE],
                capture_output=True,
                text=True,
                timeout=3,
                check=False,
            )
            image_ready = check.returncode == 0
        except (OSError, subprocess.TimeoutExpired):
            image_ready = False

    return {
        "service": "Memora C++ Runner",
        "docker_available": docker_available,
        "runner_image_ready": image_ready,
        "standard": "C++17",
        "limits": {
            "max_files": MAX_FILES,
            "max_source_bytes": MAX_SOURCE_BYTES,
            "max_stdin_bytes": MAX_STDIN_BYTES,
            "max_output_chars_per_stream": MAX_OUTPUT_CHARS,
            "max_request_body_bytes": MAX_REQUEST_BODY_BYTES,
            "max_concurrent_runners": MAX_CONCURRENT_RUNNERS,
            "container_memory": "256 MB",
            "container_cpus": 1,
            "compile_timeout_seconds": 5,
            "execution_timeout_seconds": 2,
            "backend_timeout_seconds": 12,
        },
    }


@app.post("/api/compile-run", response_model=CompileResponse)
def compile_run(request: CompileRequest):
    names = [item.name for item in request.files]

    if len(set(names)) != len(names):
        raise HTTPException(400, "Duplicate source file names are not allowed.")

    if not any(
        PurePosixPath(name).suffix.lower() in {".cpp", ".cc", ".cxx"}
        for name in names
    ):
        raise HTTPException(
            400,
            "At least one .cpp, .cc or .cxx source file is required.",
        )

    if len(request.stdin.encode("utf-8")) > MAX_STDIN_BYTES:
        raise HTTPException(413, "Standard input exceeds 32 KB.")

    total = sum(len(item.content.encode("utf-8")) for item in request.files)
    if total > MAX_SOURCE_BYTES:
        raise HTTPException(413, "Total source size exceeds 256 KB.")

    if not shutil.which(DOCKER):
        raise HTTPException(503, "Docker is not installed on the backend host.")

    # Validate every path before creating any files.
    validated_files = [
        (item, validate_name(item.name))
        for item in request.files
    ]

    if not RUNNER_SLOTS.acquire(blocking=False):
        raise HTTPException(
            429,
            "Memora is currently running the maximum number of jobs. Try again shortly.",
        )

    try:
        with tempfile.TemporaryDirectory(prefix="memora-job-") as temporary:
            work = Path(temporary)
            work.chmod(0o755)

            for item, relative in validated_files:
                destination = work.joinpath(*relative.parts)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_text(item.content, encoding="utf-8")

            (work / ".memora_stdin").write_text(
                request.stdin,
                encoding="utf-8",
            )

            command = [
                DOCKER, "run", "--rm",
                "--network", "none",
                "--init",
                "--hostname", "memora-job",
                "--workdir", "/workspace",
                "--memory", "256m",
                "--memory-swap", "256m",
                "--cpus", "1.0",
                "--pids-limit", "64",
                "--read-only",
                "--tmpfs",
                "/tmp:rw,exec,nosuid,nodev,size=64m,uid=65534,gid=65534",
                "--security-opt", "no-new-privileges",
                "--cap-drop", "ALL",
                "--user", "65534:65534",
                "--ulimit", "cpu=5:5",
                "--ulimit", "fsize=1048576:1048576",
                "--ulimit", "nofile=64:64",
                "--ulimit", "core=0:0",
                "--mount",
                f"type=bind,src={work},dst=/workspace,readonly",
                "--entrypoint", "/runner.sh",
                RUNNER_IMAGE,
            ]

            started = time.monotonic()

            try:
                result = subprocess.run(
                    command,
                    capture_output=True,
                    text=True,
                    timeout=12,
                    check=False,
                )

            except subprocess.TimeoutExpired as exc:
                elapsed_ms = (time.monotonic() - started) * 1000

                raw_stdout = exc.stdout or ""
                raw_stderr = exc.stderr or ""

                if isinstance(raw_stdout, bytes):
                    raw_stdout = raw_stdout.decode("utf-8", errors="replace")

                if isinstance(raw_stderr, bytes):
                    raw_stderr = raw_stderr.decode("utf-8", errors="replace")

                stdout, stdout_truncated = clean_limited_output(
                    raw_stdout, STDOUT_TRUNCATION_MARKER
                )
                stderr, stderr_truncated = clean_limited_output(
                    raw_stderr, STDERR_TRUNCATION_MARKER
                )

                return CompileResponse(
                    compile_success=False,
                    exit_code=None,
                    stdout=stdout,
                    stderr=(
                        stderr
                        + "\nBackend execution timed out (12-second hard limit)."
                    ),
                    timed_out=True,
                    timeout_phase="backend",
                    wall_time_ms=round(elapsed_ms, 2),
                    output_truncated=stdout_truncated or stderr_truncated,
                )

            except OSError as exc:
                raise HTTPException(
                    503,
                    f"Could not start the isolated runner: {exc}",
                ) from exc

            elapsed_ms = (time.monotonic() - started) * 1000

            raw_output = result.stdout or ""
            raw_error = result.stderr or ""

            output, stdout_truncated = clean_limited_output(
                raw_output, STDOUT_TRUNCATION_MARKER
            )
            error, stderr_truncated = clean_limited_output(
                raw_error, STDERR_TRUNCATION_MARKER
            )
            output_truncated = stdout_truncated or stderr_truncated

            compile_success = "MEMORA_COMPILE_OK" in raw_output
            timed_out = result.returncode in (124, 137)

            if timed_out:
                timeout_phase = "execution" if compile_success else "compilation"
            else:
                timeout_phase = None

            # Remove only the first internal protocol marker.
            output = output.replace("MEMORA_COMPILE_OK\n", "", 1)

            return CompileResponse(
                compile_success=compile_success,
                exit_code=result.returncode if compile_success else None,
                stdout=output,
                stderr=error,
                timed_out=timed_out,
                timeout_phase=timeout_phase,
                wall_time_ms=round(elapsed_ms, 2),
                output_truncated=output_truncated,
            )
    finally:
        RUNNER_SLOTS.release()
