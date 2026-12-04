from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path, PurePosixPath
from typing import Annotated

from fastapi import FastAPI, HTTPException
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field

RUNNER_IMAGE = os.getenv("MEMORA_RUNNER_IMAGE", "memora-cpp-runner:latest")
DOCKER = os.getenv("MEMORA_DOCKER", "docker")
MAX_FILES = 32
MAX_SOURCE_BYTES = 256 * 1024
MAX_STDIN_BYTES = 32 * 1024
MAX_OUTPUT_CHARS = 48_000
ALLOWED_EXTENSIONS = {".cpp", ".cc", ".cxx", ".h", ".hpp", ".hh", ".hxx"}

app = FastAPI(title="Memora C++ Runner API", version="1.0.0")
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


def validate_name(name: str) -> PurePosixPath:
    path = PurePosixPath(name)
    if path.is_absolute() or any(part in ("", ".", "..") for part in path.parts):
        raise HTTPException(400, f"Invalid source path: {name}")
    if not path.parts or path.suffix.lower() not in ALLOWED_EXTENSIONS:
        raise HTTPException(400, f"Unsupported source file: {name}")
    if any(not re.fullmatch(r"[A-Za-z0-9_.-]+", part) for part in path.parts):
        raise HTTPException(400, f"Unsafe source path: {name}")
    return path


@app.get("/health")
def health():
    check = subprocess.run(
        [DOCKER, "image", "inspect", RUNNER_IMAGE],
        capture_output=True, text=True, timeout=3,
    )
    return {
        "service": "Memora C++ Runner",
        "runner_image_ready": check.returncode == 0,
        "standard": "C++17",
    }


@app.post("/api/compile-run", response_model=CompileResponse)
def compile_run(request: CompileRequest):
    names = [item.name for item in request.files]
    if len(set(names)) != len(names):
        raise HTTPException(400, "Duplicate source file names are not allowed.")
    if not any(PurePosixPath(name).suffix.lower() in {".cpp", ".cc", ".cxx"} for name in names):
        raise HTTPException(400, "At least one .cpp, .cc or .cxx source file is required.")
    if len(request.stdin.encode("utf-8")) > MAX_STDIN_BYTES:
        raise HTTPException(413, "Standard input exceeds 32 KB.")
    total = sum(len(item.content.encode("utf-8")) for item in request.files)
    if total > MAX_SOURCE_BYTES:
        raise HTTPException(413, "Total source size exceeds 256 KB.")
    if not shutil.which(DOCKER):
        raise HTTPException(503, "Docker is not installed on the backend host.")

    with tempfile.TemporaryDirectory(prefix="memora-job-") as temporary:
        work = Path(temporary)
        work.chmod(0o755)
        for item in request.files:
            relative = validate_name(item.name)
            destination = work.joinpath(*relative.parts)
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_text(item.content, encoding="utf-8")
        (work / ".memora_stdin").write_text(request.stdin, encoding="utf-8")

        command = [
            DOCKER, "run", "--rm",
            "--network", "none",
            "--memory", "256m", "--memory-swap", "256m",
            "--cpus", "1.0", "--pids-limit", "64",
            "--read-only",
            "--tmpfs", "/tmp:rw,exec,nosuid,nodev,size=64m,uid=65534,gid=65534",
            "--security-opt", "no-new-privileges",
            "--cap-drop", "ALL",
            "--user", "65534:65534",
            "--ulimit", "cpu=5:5",
            "--ulimit", "fsize=1048576:1048576",
            "--mount", f"type=bind,src={work},dst=/workspace,readonly",
            "--entrypoint", "/runner.sh",
            RUNNER_IMAGE,
        ]
        try:
            result = subprocess.run(
                command, capture_output=True, text=True, timeout=12, check=False,
            )
        except subprocess.TimeoutExpired as exc:
            return CompileResponse(
                compile_success=False, exit_code=None,
                stdout=(exc.stdout or "")[:MAX_OUTPUT_CHARS] if isinstance(exc.stdout, str) else "",
                stderr="Backend execution timed out (12-second hard limit).",
                timed_out=True,
            )
        except OSError as exc:
            raise HTTPException(503, f"Could not start the isolated runner: {exc}") from exc

        output = result.stdout[:MAX_OUTPUT_CHARS]
        error = result.stderr[:MAX_OUTPUT_CHARS]
        compile_success = "MEMORA_COMPILE_OK" in output
        return CompileResponse(
            compile_success=compile_success,
            exit_code=result.returncode if compile_success else None,
            stdout=output.replace("MEMORA_COMPILE_OK\n", ""),
            stderr=error,
            timed_out=result.returncode == 124,
        )
