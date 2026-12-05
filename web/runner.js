"use strict";

const apiUrl = document.getElementById("apiUrl");
const source = document.getElementById("source");
const extraFiles = document.getElementById("extraFiles");
const fileStatus = document.getElementById("fileStatus");
const statusBox = document.getElementById("status");
const stderrBox = document.getElementById("stderr");
const stdoutBox = document.getElementById("stdout");
const runButton = document.getElementById("run");
const healthStatus = document.getElementById("healthStatus");
const runtimeMetrics = document.getElementById("runtimeMetrics");

const metricDuration = document.getElementById("metricDuration");
const metricExitCode = document.getElementById("metricExitCode");
const metricTimeout = document.getElementById("metricTimeout");
const metricOutput = document.getElementById("metricOutput");

const MAX_FILES = 32;
const MAX_SOURCE_BYTES = 256 * 1024;
const MAX_STDIN_BYTES = 32 * 1024;

apiUrl.value = localStorage.getItem("memoraRunnerApi") || "";

function getBackendUrl() {
    return apiUrl.value.trim().replace(/\/+$/, "");
}

function isValidBackendUrl(base) {
    return /^https:\/\//i.test(base) ||
        /^http:\/\/(localhost|127\.0\.0\.1)(:\d+)?$/i.test(base);
}

function setHealth(message, state = "unknown") {
    healthStatus.textContent = message;
    healthStatus.dataset.state = state;
}

function setMetric(element, value) {
    element.textContent = value;
}

async function checkBackendHealth() {
    const base = getBackendUrl();

    if (!base) {
        setHealth("Backend URL not configured", "unknown");
        return;
    }

    if (!isValidBackendUrl(base)) {
        setHealth("Invalid backend URL", "error");
        return;
    }

    setHealth("Checking backend…", "checking");

    try {
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), 5000);

        let response;
        try {
            response = await fetch(base + "/health", {
                method: "GET",
                cache: "no-store",
                signal: controller.signal
            });
        } finally {
            clearTimeout(timer);
        }

        if (!response.ok) {
            throw new Error("Health endpoint returned HTTP " + response.status);
        }

        const health = await response.json();

        if (health.docker_available && health.runner_image_ready) {
            setHealth("Backend online · Docker ready · Runner image ready", "ready");
        } else if (health.docker_available) {
            setHealth("Backend online · Docker available · Runner image missing", "warning");
        } else {
            setHealth("Backend online · Docker unavailable", "warning");
        }
    } catch (error) {
        const message = error.name === "AbortError"
            ? "Backend health check timed out"
            : "Backend unavailable · " + error.message;

        setHealth(message, "error");
    }
}

function resetMetrics() {
    runtimeMetrics.hidden = true;
    setMetric(metricDuration, "—");
    setMetric(metricExitCode, "—");
    setMetric(metricTimeout, "—");
    setMetric(metricOutput, "—");
}

function displayMetrics(result) {
    runtimeMetrics.hidden = false;

    const duration = Number(result.wall_time_ms);
    setMetric(
        metricDuration,
        Number.isFinite(duration) ? duration.toFixed(2) + " ms" : "Not reported"
    );

    setMetric(
        metricExitCode,
        result.exit_code === null || result.exit_code === undefined
            ? "Not available"
            : String(result.exit_code)
    );

    setMetric(
        metricTimeout,
        result.timed_out
            ? (result.timeout_phase || "Unknown") + " timeout"
            : "No"
    );

    setMetric(
        metricOutput,
        result.output_truncated ? "Truncated" : "Complete"
    );
}

function showResult(result) {
    displayMetrics(result);

    stderrBox.textContent = result.stderr ||
        (result.compile_success ? "No compiler diagnostics." : "Compilation failed.");

    stdoutBox.textContent = result.stdout || "(no program output)";

    if (result.timed_out) {
        statusBox.textContent = result.timeout_phase === "backend"
            ? "Backend execution exceeded its hard time limit."
            : result.timeout_phase === "execution"
                ? "Compilation succeeded, but program execution timed out."
                : "Compilation timed out before the program could run.";

        statusBox.dataset.state = "warning";
        return;
    }

    if (!result.compile_success) {
        statusBox.textContent = "Compilation failed. Review compiler diagnostics.";
        statusBox.dataset.state = "error";
        return;
    }

    if (result.exit_code !== 0) {
        statusBox.textContent =
            "Compilation succeeded, but the program exited with code " +
            result.exit_code + ".";
        statusBox.dataset.state = "warning";
        return;
    }

    statusBox.textContent = "Compilation and execution completed successfully.";
    statusBox.dataset.state = "success";
}

extraFiles.addEventListener("change", () => {
    const count = extraFiles.files.length;

    fileStatus.textContent = count
        ? count + " additional file(s) selected. Total submitted files: " + (count + 1) + "."
        : "No additional files selected. The editor is submitted as main.cpp.";
});

apiUrl.addEventListener("change", checkBackendHealth);
apiUrl.addEventListener("blur", checkBackendHealth);

document.getElementById("reset").addEventListener("click", () => {
    source.value = '#include <iostream>\n#include <vector>\n\nint main() {\n    std::vector<int> values{10, 20, 30, 40};\n    int total = 0;\n\n    for (int value : values) {\n        total += value;\n    }\n\n    std::cout << "Memora C++17 is working!\\n";\n    std::cout << "Total: " << total << \'\\n\';\n    return 0;\n}\n';

    document.getElementById("stdin").value = "";
    extraFiles.value = "";
    fileStatus.textContent =
        "No additional files selected. The editor is submitted as main.cpp.";

    statusBox.textContent = "Example restored. Ready to compile.";
    statusBox.dataset.state = "unknown";
    stderrBox.textContent = "No diagnostics yet.";
    stdoutBox.textContent = "No program output yet.";
    resetMetrics();
});

runButton.addEventListener("click", async () => {
    const base = getBackendUrl();

    if (!isValidBackendUrl(base)) {
        statusBox.textContent =
            "Enter a valid backend HTTPS URL (or localhost URL for development).";
        statusBox.dataset.state = "error";
        return;
    }

    if (!source.value.trim()) {
        statusBox.textContent = "Enter C++ source code.";
        statusBox.dataset.state = "error";
        return;
    }

    if (extraFiles.files.length + 1 > MAX_FILES) {
        statusBox.textContent = "Maximum " + MAX_FILES +
            " source files are allowed, including main.cpp.";
        statusBox.dataset.state = "error";
        return;
    }

    const files = [{
        name: "main.cpp",
        content: source.value
    }];

    try {
        let totalBytes = new TextEncoder().encode(source.value).length;

        for (const file of extraFiles.files) {
            const content = await file.text();
            totalBytes += new TextEncoder().encode(content).length;

            files.push({
                name: file.webkitRelativePath || file.name,
                content
            });
        }

        if (totalBytes > MAX_SOURCE_BYTES) {
            throw new Error("Combined source files exceed the 256 KB limit.");
        }

        const stdin = document.getElementById("stdin").value;

        if (new TextEncoder().encode(stdin).length > MAX_STDIN_BYTES) {
            throw new Error("Standard input exceeds the 32 KB limit.");
        }

        statusBox.textContent =
            "Compiling and running in the isolated C++17 environment…";
        statusBox.dataset.state = "checking";

        stderrBox.textContent = "Waiting for compiler diagnostics…";
        stdoutBox.textContent = "Waiting for program output…";
        resetMetrics();

        runButton.disabled = true;
        runButton.textContent = "Running…";

        localStorage.setItem("memoraRunnerApi", base);

        const response = await fetch(base + "/api/compile-run", {
            method: "POST",
            headers: {
                "Content-Type": "application/json"
            },
            body: JSON.stringify({
                files,
                stdin
            })
        });

        let result;

        try {
            result = await response.json();
        } catch {
            throw new Error("Backend returned an invalid response.");
        }

        if (!response.ok) {
            throw new Error(
                result.detail || "Backend request failed (HTTP " +
                response.status + ")."
            );
        }

        showResult(result);

        if (result.output_truncated) {
            stderrBox.textContent +=
                "\n\n[Memora warning: compiler or program output was truncated by the backend limit.]";
        }
    } catch (error) {
        statusBox.textContent = "Runner error: " + error.message;
        statusBox.dataset.state = "error";

        if (error instanceof TypeError) {
            stderrBox.textContent =
                "Could not reach the backend. Check the URL, network and CORS configuration.";
        }
    } finally {
        runButton.disabled = false;
        runButton.textContent = "Compile & Run";
    }
});

resetMetrics();
checkBackendHealth();
