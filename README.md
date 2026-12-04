
# Memora
### Memory & Performance Engineering Workbench

Memora is a browser-based C/C++ engineering workbench for exploring memory layouts, inspecting source projects, and identifying potential memory-management and performance concerns.

It combines a native C++ engine compiled to WebAssembly with browser-based project inspection tools.

## Features

| Module | Description |
|---|---|
| Memory Layout Analyzer | Calculates field offsets, alignment, padding, and structure size for supported data types |
| C/C++ Struct Parser | Parses supported structure declarations for layout analysis |
| Project Workspace | Loads and browses local C/C++ project files |
| Source Code Scanner | Scans multiple source files for common C/C++ constructs and allocation patterns |
| Memory Risk Analyzer | Reports potential memory-management, buffer-safety, and performance concerns |
| Engineering Workbench | Provides a central dashboard to access the tools |

## Technology Stack

- C++17
- CMake
- Emscripten
- WebAssembly
- HTML, CSS, JavaScript
- Git and GitHub Pages

## Architecture

```text
                Memora Web Interface
                         |
          +--------------+--------------+
          |              |              |
     Layout Tool    Project Tools   Risk Analyzer
          |              |              |
          +--------------+--------------+
                         |
                 WebAssembly Module
                         |
                  C++ Memory Engine
```

The browser-based source scanner and risk analyzer use static pattern-based analysis. Their findings are potential indicators and require manual review. They do not compile or execute the selected project.

## Run Locally

### 1. Clone the repository

```bash
git clone https://github.com/ouramcproject/Memora.git
cd Memora
```

### 2. Build the native C++ engine

```bash
cmake -S . -B build
cmake --build build
```

### 3. Run tests

```bash
ctest --test-dir build --output-on-failure
```

### 4. Start the web interface

```bash
cd web
python3 -m http.server 8000
```

Open `http://localhost:8000/workbench.html`.

## WebAssembly Build

With Emscripten installed and activated:

```bash
emcmake cmake -S . -B build-wasm
cmake --build build-wasm
```

The generated WebAssembly JavaScript and `.wasm` files should be placed in the `web/` directory as configured by the project's build setup.

## GitHub Pages

The website is deployed from the `web/` directory using the GitHub Actions workflow in `.github/workflows/pages.yml`.

After enabling GitHub Pages with **GitHub Actions** as the build and deployment source, each push to `main` can publish the web interface.

## Project Structure

```text
Memora/
├── engine/
│   ├── include/
│   ├── src/
│   └── tests/
├── wasm/
│   └── bindings.cpp
├── web/
│   ├── index.html
│   ├── workbench.html
│   ├── project.html
│   ├── scan.html
│   ├── risk.html
│   ├── app.js
│   ├── style.css
│   ├── memora.js
│   └── memora.wasm
├── CMakeLists.txt
└── README.md
```

## C++17 Compile & Run Backend

The `backend/` directory contains a FastAPI service and a Docker-based restricted runner. See [backend/README.md](backend/README.md) for setup, deployment and security requirements. GitHub Pages hosts only the frontend; the backend must be deployed separately on a dedicated Linux VM with Docker.

## Current Limitations

- Layout calculations cover the data types currently supported by the C++ engine.
- Struct parsing supports a defined subset of C/C++ declarations, not the complete language grammar.
- Project scanning and risk detection are heuristic static analysis, not full compiler diagnostics.
- Runtime memory usage and CPU performance are not measured by the current browser tools.
- Browser project inspection is performed locally; selected project files are not uploaded to a server.

## Team Project

Memora is developed as a CSE-AIML engineering project with an emphasis on C++, memory organization, systems concepts, and browser-based engineering tools.

## License

Add a license before distributing or reusing this project publicly.
