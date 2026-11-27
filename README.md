# Memora

Memory & Performance Engineering Workbench

Memora is a browser-based engineering workbench designed to
help students and software professionals understand memory
layouts and investigate performance strategies.

## Technology

- C++17
- CMake
- Emscripten
- WebAssembly
- HTML, CSS and JavaScript
- GitHub Pages

## Current Modules

- Memora Core: reusable C++ engine
- Native CLI: local engine development interface
- Engine Tests: basic correctness verification

## Build the Native Engine

```bash
cmake -S . -B build
cmake --build build
