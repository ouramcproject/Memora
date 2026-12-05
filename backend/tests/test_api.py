import asyncio
from pathlib import Path
from types import SimpleNamespace

import pytest
from fastapi import HTTPException
from fastapi.testclient import TestClient

from backend.api import main

client = TestClient(main.app)


@pytest.mark.parametrize("name", [
    "../escape.cpp", "/absolute.cpp", "folder/../../escape.cpp",
    "bad name.cpp", "notes.txt",
])
def test_rejects_unsafe_or_unsupported_paths(name):
    with pytest.raises(HTTPException):
        main.validate_name(name)


def test_accepts_nested_source_and_header_paths():
    assert str(main.validate_name("src/module.cpp")) == "src/module.cpp"
    assert str(main.validate_name("include/module.hpp")) == "include/module.hpp"


def test_health_reports_runner_image(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")
    monkeypatch.setattr(main.subprocess, "run",
                        lambda *args, **kwargs: SimpleNamespace(returncode=0))
    response = client.get("/health")
    assert response.status_code == 200
    assert response.json()["runner_image_ready"] is True


def test_multifile_compile_request_mount_is_readable_and_restricted(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")

    def fake_run(command, **kwargs):
        assert command[command.index("--network") + 1] == "none"
        assert command[command.index("--memory") + 1] == "256m"
        mount = next(x for x in command if x.startswith("type=bind,src="))
        workspace = Path(mount.split("src=", 1)[1].split(",dst=", 1)[0])
        assert workspace.stat().st_mode & 0o755 == 0o755
        assert (workspace / "main.cpp").is_file()
        assert (workspace / "src" / "math.cpp").is_file()
        assert (workspace / "include" / "math.hpp").is_file()
        return SimpleNamespace(
            returncode=0,
            stdout="MEMORA_COMPILE_OK\n42\n",
            stderr="",
        )

    monkeypatch.setattr(main.subprocess, "run", fake_run)
    response = client.post("/api/compile-run", json={
        "files": [
            {"name": "main.cpp", "content": '#include "math.hpp"\nint main(){return add(20,22)==42?0:1;}'},
            {"name": "src/math.cpp", "content": '#include "math.hpp"\nint add(int a,int b){return a+b;}'},
            {"name": "include/math.hpp", "content": "int add(int,int);"},
        ],
        "stdin": "",
    })
    assert response.status_code == 200
    assert response.json()["compile_success"] is True
    assert response.json()["exit_code"] == 0
    assert "42" in response.json()["stdout"]


def test_compile_failure_returns_diagnostics(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")
    monkeypatch.setattr(main.subprocess, "run", lambda *args, **kwargs:
        SimpleNamespace(returncode=1, stdout="", stderr="expected ';'"))
    response = client.post("/api/compile-run", json={
        "files": [{"name": "main.cpp", "content": "int main( { "}],
    })
    assert response.status_code == 200
    assert response.json()["compile_success"] is False
    assert "expected" in response.json()["stderr"]


def test_duplicate_names_are_rejected():
    response = client.post("/api/compile-run", json={"files": [
        {"name": "main.cpp", "content": "int main(){}"},
        {"name": "main.cpp", "content": "int main(){}"},
    ]})
    assert response.status_code == 400


def test_health_reports_missing_docker(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: None)
    response = client.get("/health")

    assert response.status_code == 200
    assert response.json()["docker_available"] is False
    assert response.json()["runner_image_ready"] is False


def test_success_response_includes_runtime_metrics(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")

    def fake_run(command, **kwargs):
        return SimpleNamespace(
            returncode=0,
            stdout="MEMORA_COMPILE_OK\n42\n",
            stderr="",
        )

    monkeypatch.setattr(main.subprocess, "run", fake_run)

    response = client.post("/api/compile-run", json={
        "files": [{"name": "main.cpp", "content": "int main(){return 0;}"}],
    })

    data = response.json()
    assert response.status_code == 200
    assert data["compile_success"] is True
    assert data["exit_code"] == 0
    assert data["wall_time_ms"] >= 0
    assert data["timed_out"] is False
    assert data["timeout_phase"] is None
    assert data["output_truncated"] is False


def test_execution_timeout_is_identified(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")
    monkeypatch.setattr(
        main.subprocess,
        "run",
        lambda *args, **kwargs: SimpleNamespace(
            returncode=124,
            stdout="MEMORA_COMPILE_OK\n",
            stderr="Program exceeded the 2-second execution limit.",
        ),
    )

    response = client.post("/api/compile-run", json={
        "files": [{"name": "main.cpp", "content": "int main(){while(true){}}"}],
    })

    data = response.json()
    assert data["compile_success"] is True
    assert data["timed_out"] is True
    assert data["timeout_phase"] == "execution"


def test_compilation_timeout_is_identified(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")
    monkeypatch.setattr(
        main.subprocess,
        "run",
        lambda *args, **kwargs: SimpleNamespace(
            returncode=124,
            stdout="=== C++17 COMPILATION ===\n",
            stderr="Compilation exceeded the 5-second limit.",
        ),
    )

    response = client.post("/api/compile-run", json={
        "files": [{"name": "main.cpp", "content": "int main(){return 0;}"}],
    })

    data = response.json()
    assert data["compile_success"] is False
    assert data["timed_out"] is True
    assert data["timeout_phase"] == "compilation"


@pytest.mark.parametrize("name", [
    "src/./main.cpp",
    "src//main.cpp",
    r"src\\main.cpp",
])
def test_rejects_noncanonical_source_paths(name):
    with pytest.raises(HTTPException):
        main.validate_name(name)


@pytest.mark.parametrize(
    ("stream", "marker"),
    [
        ("stdout", main.STDOUT_TRUNCATION_MARKER),
        ("stderr", main.STDERR_TRUNCATION_MARKER),
    ],
)
def test_output_truncation_marker_is_reported_and_hidden(
    monkeypatch, stream, marker
):
    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")

    def fake_run(command, **kwargs):
        return SimpleNamespace(
            returncode=0,
            stdout=(
                "MEMORA_COMPILE_OK\\nvisible output\\n" + marker
                if stream == "stdout"
                else "MEMORA_COMPILE_OK\\nvisible output\\n"
            ),
            stderr=(
                "diagnostic output\\n" + marker
                if stream == "stderr"
                else ""
            ),
        )

    monkeypatch.setattr(main.subprocess, "run", fake_run)

    response = client.post("/api/compile-run", json={
        "files": [{"name": "main.cpp", "content": "int main(){return 0;}"}],
    })

    data = response.json()
    assert response.status_code == 200
    assert data["output_truncated"] is True
    assert marker not in data["stdout"]
    assert marker not in data["stderr"]



def test_rejects_oversized_request_body_before_json_parsing():
    response = client.post(
        "/api/compile-run",
        content=b" " * (main.MAX_REQUEST_BODY_BYTES + 1),
        headers={"Content-Type": "application/json"},
    )

    assert response.status_code == 413
    assert "2 MiB" in response.json()["detail"]


def test_health_reports_request_and_concurrency_limits(monkeypatch):
    monkeypatch.setattr(main.shutil, "which", lambda _: None)

    data = client.get("/health").json()

    assert data["limits"]["max_request_body_bytes"] == 2 * 1024 * 1024
    assert data["limits"]["max_concurrent_runners"] == 2


def test_rejects_job_when_runner_capacity_is_full(monkeypatch):
    class BusySemaphore:
        def acquire(self, blocking=False):
            return False

        def release(self):
            raise AssertionError("A slot must not be released if it was not acquired.")

    monkeypatch.setattr(main.shutil, "which", lambda _: "/usr/bin/docker")
    monkeypatch.setattr(main, "RUNNER_SLOTS", BusySemaphore())

    response = client.post("/api/compile-run", json={
        "files": [{"name": "main.cpp", "content": "int main(){return 0;}"}],
    })

    assert response.status_code == 429
    assert "maximum number of jobs" in response.json()["detail"]





def test_streamed_request_body_limit_without_content_length():
    middleware = main.RequestBodyLimitMiddleware(
        lambda scope, receive, send: None,
        main.MAX_REQUEST_BODY_BYTES,
    )

    scope = {
        "type": "http",
        "method": "POST",
        "path": "/api/compile-run",
        "headers": [],
    }

    chunks = [
        {
            "type": "http.request",
            "body": b"x" * (main.MAX_REQUEST_BODY_BYTES // 2),
            "more_body": True,
        },
        {
            "type": "http.request",
            "body": b"x" * (main.MAX_REQUEST_BODY_BYTES // 2 + 1),
            "more_body": True,
        },
    ]

    sent = []

    async def receive():
        return chunks.pop(0)

    async def send(message):
        sent.append(message)

    async def downstream(scope, receive, send):
        raise AssertionError("Oversized request reached the application.")

    middleware.app = downstream

    asyncio.run(middleware(scope, receive, send))

    assert sent[0]["status"] == 413
    assert b"2 MiB" in sent[1]["body"]
