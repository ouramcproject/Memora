const apiUrl = document.getElementById("apiUrl");
const source = document.getElementById("source");
const extraFiles = document.getElementById("extraFiles");
const fileStatus = document.getElementById("fileStatus");
const statusBox = document.getElementById("status");
const stderrBox = document.getElementById("stderr");
const stdoutBox = document.getElementById("stdout");

apiUrl.value = localStorage.getItem("memoraRunnerApi") || "";
extraFiles.addEventListener("change", () => {
    fileStatus.textContent = extraFiles.files.length
        ? extraFiles.files.length + " additional file(s) selected."
        : "No additional files selected.";
});

document.getElementById("reset").addEventListener("click", () => {
    source.value = '#include <iostream>\nint main() {\n    std::cout << "Hello from Memora!\\n";\n    return 0;\n}\n';
    document.getElementById("stdin").value = "";
    extraFiles.value = "";
    fileStatus.textContent = "No additional files selected. The editor is submitted as main.cpp.";
});

document.getElementById("run").addEventListener("click", async () => {
    const base = apiUrl.value.trim().replace(/\/+$/, "");
    if (!/^https:\/\//i.test(base) && !/^http:\/\/(localhost|127\.0\.0\.1)(:\d+)?$/i.test(base)) {
        statusBox.textContent = "Enter the backend HTTPS URL first.";
        return;
    }
    if (!source.value.trim()) {
        statusBox.textContent = "Enter C++ source code.";
        return;
    }

    const files = [{name: "main.cpp", content: source.value}];
    try {
        for (const file of extraFiles.files) {
            files.push({name: file.webkitRelativePath || file.name, content: await file.text()});
        }
        statusBox.textContent = "Compiling and running in the isolated C++17 runner…";
        stderrBox.textContent = "";
        stdoutBox.textContent = "";
        document.getElementById("run").disabled = true;
        localStorage.setItem("memoraRunnerApi", base);

        const response = await fetch(base + "/api/compile-run", {
            method: "POST",
            headers: {"Content-Type": "application/json"},
            body: JSON.stringify({files, stdin: document.getElementById("stdin").value})
        });
        const result = await response.json();
        if (!response.ok) throw new Error(result.detail || "Backend request failed (" + response.status + ").");
        stderrBox.textContent = result.stderr || (result.compile_success ? "No compiler diagnostics." : "Compilation failed.");
        stdoutBox.textContent = result.stdout || "(no output)";
        statusBox.textContent = result.compile_success
            ? "Compilation successful · exit code " + result.exit_code + (result.timed_out ? " · execution timed out" : "")
            : "Compilation failed. Check compiler diagnostics.";
    } catch (error) {
        statusBox.textContent = "Runner error: " + error.message;
    } finally {
        document.getElementById("run").disabled = false;
    }
});
