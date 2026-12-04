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
