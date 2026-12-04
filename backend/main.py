import base64
import os
import re
import time
from typing import Optional

import docker
from docker.errors import DockerException, ImageNotFound
from fastapi import FastAPI, HTTPException
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field

RUNNER_IMAGE = os.getenv("MEMORA_RUNNER_IMAGE", "memora-cpp-runner:latest")
MAX_SOURCE_BYTES = 64 * 1024
MAX_INPUT_BYTES = 16 * 1024
MAX_OUTPUT_BYTES = 16 * 1024
COMPILE_TIMEOUT_SECONDS = 8
RUN_TIMEOUT_SECONDS = 3

app = FastAPI(
    title="Memora C++ Runner",
    version="1.0.0",
    description="Restricted C++17 compile-and-run API for the Memora workbench.",
)

origins = [x.strip() for x in os.getenv("MEMORA_ALLOWED_ORIGINS", "*").split(",") if x.strip()]
app.add_middleware(
    CORSMiddleware,
    allow_origins=origins,
    allow_methods=["GET", "POST"],
    allow_headers=["Content-Type"],
)


class RunRequest(BaseModel):
    source: str = Field(min_length=1)
    stdin: str = Field(default="", max_length=MAX_INPUT_BYTES)


class RunResponse(BaseModel):
    status: str
    output: str
    exit_code: Optional[int] = None
    duration_ms: int


def clean_output(raw: bytes) -> str:
    return raw[:MAX_OUTPUT_BYTES].decode("utf-8", errors="replace")


@app.get("/health")
def health():
    try:
        client = docker.from_env()
        client.ping()
        client.images.get(RUNNER_IMAGE)
        return {"status": "ok", "compiler_image": RUNNER_IMAGE}
    except (DockerException, ImageNotFound) as exc:
        raise HTTPException(status_code=503, detail=f"Runner unavailable: {exc.__class__.__name__}")


@app.post("/api/run", response_model=RunResponse)
def run_cpp(request: RunRequest):
    source_bytes = request.source.encode("utf-8")
    if len(source_bytes) > MAX_SOURCE_BYTES:
        raise HTTPException(status_code=413, detail="Source exceeds the 64 KiB limit.")
    if "\x00" in request.source:
        raise HTTPException(status_code=400, detail="Source contains a null byte.")

    source_b64 = base64.b64encode(source_bytes).decode("ascii")
    stdin_b64 = base64.b64encode(request.stdin.encode("utf-8")).decode("ascii")
    script = r"""
set -o pipefail
printf '%s' "$MEMORA_SOURCE_B64" | base64 -d > /work/main.cpp
echo '--- COMPILATION (clang++ -std=c++17) ---'
clang++ -std=c++17 -O0 -pipe -Wall -Wextra /work/main.cpp -o /work/program 2>&1 | head -c 16384
compile_status=$?
if [ "$compile_status" -ne 0 ]; then exit "$compile_status"; fi
echo
echo '--- PROGRAM OUTPUT ---'
printf '%s' "$MEMORA_STDIN_B64" | base64 -d | timeout 3s /work/program 2>&1 | head -c 16384
exit ${PIPESTATUS[1]}
"""
    try:
        client = docker.from_env(timeout=COMPILE_TIMEOUT_SECONDS + RUN_TIMEOUT_SECONDS + 5)
        started = time.monotonic()
        container = client.containers.run(
            RUNNER_IMAGE,
            command=["bash", "-lc", script],
            environment={
                "MEMORA_SOURCE_B64": source_b64,
                "MEMORA_STDIN_B64": stdin_b64,
            },
            detach=True,
            network_disabled=True,
            mem_limit="256m",
            memswap_limit="256m",
            nano_cpus=500_000_000,
            pids_limit=64,
            read_only=True,
            tmpfs={"/work": "rw,exec,nosuid,nodev,size=64m,uid=65534,gid=65534"},
            user="65534:65534",
            cap_drop=["ALL"],
            security_opt=["no-new-privileges:true"],
            working_dir="/work",
            init=True,
            labels={"app": "memora-cpp-runner"},
        )
        try:
            result = container.wait(timeout=COMPILE_TIMEOUT_SECONDS + RUN_TIMEOUT_SECONDS + 2)
            logs = container.logs(stdout=True, stderr=True)
            exit_code = int(result.get("StatusCode", 1))
        except Exception:
            container.kill()
            logs = container.logs(stdout=True, stderr=True)
            exit_code = 124
        finally:
            container.remove(force=True)
        elapsed = int((time.monotonic() - started) * 1000)
        output = clean_output(logs)
        status = "success" if exit_code == 0 else ("timeout" if exit_code == 124 or b"timed out" in logs else "error")
        return RunResponse(status=status, output=output, exit_code=exit_code, duration_ms=elapsed)
    except DockerException as exc:
        raise HTTPException(status_code=503, detail=f"Execution service unavailable: {exc.__class__.__name__}")
