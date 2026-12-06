
# Memora
### Memory & Performance Engineering Workbench

Memora is a browser-based C/C++ engineering workbench for exploring memory layouts, inspecting source projects, and identifying potential memory-management and performance concerns.

It combines a browser-based workbench, a native Clang AST analyzer, and C++ memory-layout analysis components.

## Features

| Module | Description |
|---|---|
| Memory Layout Analyzer | Calculates field offsets, alignment, padding, and structure size for supported types |
| Project Analyzer | Uses the native Clang AST analyzer to inspect C/C++ projects |
| Function and Call-Graph Analysis | Reports function profiles, call relationships, recursion, and complexity metrics |
| Memory Analysis | Identifies potential allocation, release, ownership, and pointer-related issues |
| Source Scanner and Risk Analyzer | Provides supplementary heuristic checks for common source-code patterns |
| Project Workspace | Loads and browses local C/C++ project files |
| Analysis Reports | Displays and preserves generated project-analysis reports |
| C++17 Runner | Compiles and executes submitted C++17 code through the restricted Docker service |

## Technology Stack

- C++17
- CMake
- LLVM and Clang
- Python and FastAPI
- HTML, CSS, JavaScript
- IndexedDB
- Docker (restricted compile/run service)
- Git and GitHub Pages

## Architecture

```text
Browser Workbench
       |
       v
FastAPI Analysis Backend
       |
       v
Native Clang AST Analyzer
       |
       v
Project Analysis Report

Separate components:
C++ Memory Layout Engine | Docker C++17 Compile/Run Service
```

The project-analysis backend invokes a native Clang-based analyzer to inspect C/C++ source using compiler AST information. It generates function profiles, call-graph data, complexity metrics, and static memory-analysis findings. These findings require review and do not by themselves confirm runtime behavior.

## Run Locally

### 1. Build the native Clang analyzer

```bash
cmake -S . -B build
cmake --build build -j2
```

The backend expects `build/memora_analyze`.

### 2. Install Python dependencies

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r backend/requirements.txt
```

### 3. Start the analysis backend (Terminal 1)

```bash
cd ~/Memora
source .venv/bin/activate
python -m uvicorn backend.api.main:app --host 0.0.0.0 --port 8000
```

### 4. Start the frontend (Terminal 2)

```bash
cd ~/Memora
python3 -m http.server 5500 --directory ~/Memora/web --bind 0.0.0.0
```

Open `http://127.0.0.1:5500/project.html` and set the backend URL to `http://127.0.0.1:8000`.

Keep both services running while using the application.

### 5. Run backend tests

```bash
source .venv/bin/activate
python -m pytest backend/tests/ -q
```

## WebAssembly Assets

The repository includes WebAssembly assets in `web/`. The primary project-analysis workflow uses the separately built native Clang analyzer; the WebAssembly assets are not a replacement for that analyzer.

## GitHub Pages

The website is deployed from the `web/` directory using the GitHub Actions workflow in `.github/workflows/pages.yml`.

After enabling GitHub Pages with **GitHub Actions** as the build and deployment source, each push to `main` can publish the web interface.

## Project Structure

The repository is organized into `compiler/` for the native Clang analyzer, `engine/` for core analysis components, `backend/` for the FastAPI services and tests, and `web/` for the browser interface and reports.

## C++17 Compile & Run Backend

The `backend/` directory contains the FastAPI Clang analysis API and a separate Docker-based restricted C++17 compile/run service. GitHub Pages hosts only the static frontend, so the analysis API must be deployed separately. The Docker runner has additional isolation and security requirements; see [backend/README.md](backend/README.md).

## Current Limitations

- Layout calculations cover the data types currently supported by the C++ engine.
- Struct parsing supports a defined subset of C/C++ declarations, not the complete language grammar.
- Clang AST analysis provides compiler-based source inspection, but static findings are not proof of runtime defects.
- Static analysis does not replace runtime testing or profiling.
- Runtime memory and CPU measurements are not implied by static AST metrics.
- Selected source files are sent to the configured analysis backend for Clang-based project analysis.

## Team Project

Memora is developed as a CSE-AIML engineering project with an emphasis on C++, memory organization, systems concepts, and browser-based engineering tools.

## License

Add a license before distributing or reusing this project publicly.

## Final Submission Material

The consolidated project report, live demonstration script, viva preparation, and submission checklist are available in [docs/FINAL_SUBMISSION_PACK.md](docs/FINAL_SUBMISSION_PACK.md).
