from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
import time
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
STDOUT_TRUNCATION_MARKER = "MEMORA_OUTPUT_TRUNCATED_STDOUT"
STDERR_TRUNCATION_MARKER = "MEMORA_OUTPUT_TRUNCATED_STDERR"


def clean_limited_output(value: str, marker: str) -> tuple[str, bool]:
    truncated = marker in value or len(value) > MAX_OUTPUT_CHARS
    value = value.replace(marker, "")
    return value[:MAX_OUTPUT_CHARS], truncated

ALLOWED_EXTENSIONS = {
    ".cpp", ".cc", ".cxx", ".h", ".hpp", ".hh", ".hxx"
}

app = FastAPI(title="Memora C++ Runner API", version="1.1.0")

allowed_origins = os.getenv(
    "MEMORA_ALLOWED_ORIGINS",
    "https://ouramcproject.github.io,http://localhost:8000,http://127.0.0.1:8000",
).split(",")

app.add_middleware(
    CORSMiddleware,
    allow_origins=[origin.strip() for origin in allowed_origins if origin.strip()],
    allow_credentials=False,
    allow_methods=["GET", "POST"],
    allow_headers=["Content-Type"],
)


class SourceFile(BaseModel):
    name: str = Field(min_length=1, max_length=180)
    content: str = Field(max_length=MAX_SOURCE_BYTES)


class CompileRequest(BaseModel):
    files: list[SourceFile] = Field(min_length=1, max_length=MAX_FILES)
    stdin: str = Field(default="", max_length=MAX_STDIN_BYTES)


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
