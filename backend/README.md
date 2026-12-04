# Memora C++17 Compile & Run Backend

This service adds real compilation and execution to the static GitHub Pages frontend. It is designed for a **dedicated, isolated Linux VM** with Docker installed. Do not run this public service on a personal workstation or a shared production host.

## What it does

- Accepts up to 32 C++ source/header files (maximum combined source size 256 KB).
- Compiles all submitted translation units together using GCC with `-std=c++17`.
- Returns compiler diagnostics, program output and exit status.
- Accepts standard input.
- Runs each job in a fresh container with no network, 256 MB memory, one CPU, process/file-size limits, a read-only filesystem and a short execution timeout.

It is a practical C++17 workbench runner, not a promise to support every platform API, third-party library, hardware interface or operating-system operation.

## Build the sandbox image

From the repository root:

```bash
docker build -t memora-cpp-runner:latest backend/runner
```

## Start the API on a dedicated Linux VM

Install Python 3.11+, Docker Engine and the Python dependencies. Run the API as a dedicated service account on the VM; the account needs access to the Docker daemon. Keep the VM dedicated to this workload because access to the Docker daemon is highly privileged.

```bash
python3 -m venv .venv
. .venv/bin/activate
pip install -r backend/requirements.txt
export MEMORA_ALLOWED_ORIGINS="https://ouramcproject.github.io"
uvicorn backend.api.main:app --host 0.0.0.0 --port 8000
```

Put HTTPS/TLS and request-rate limiting in front of the API before making it public. Restrict inbound traffic to the API port through the VM firewall. Do not expose the Docker daemon over TCP. Add authentication and abuse controls before general public use.

Check `https://YOUR_API_HOST/health`; `runner_image_ready` must be true.

## Frontend

Open `web/runner.html` from the deployed site. Enter the backend HTTPS base URL once (for example `https://cpp-api.example.com`); the browser stores it locally. Upload additional `.cpp` and header files for multi-file projects. The main editor is submitted as `main.cpp`.

## API contract

`POST /api/compile-run`

```json
{
  "files": [
    {"name": "main.cpp", "content": "#include <iostream>\nint main(){std::cout << \"Hello Memora\\n\";}"}
  ],
  "stdin": ""
}
```

Response fields: `compile_success`, `exit_code`, `stdout`, `stderr`, `timed_out`.

## Important security boundary

The runner applies container-level restrictions, but Docker containers share the host kernel. For an internet-facing service, use a dedicated disposable VM and consider a stronger isolation runtime such as gVisor or Firecracker, plus authentication, quotas, monitoring and rate limiting. Never mount host directories other than the per-job source directory into runner containers.
