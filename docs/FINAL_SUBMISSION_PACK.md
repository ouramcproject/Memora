# Memora — Final Submission Pack

This document collects the project-report material, demonstration flow, viva preparation, and final hand-in checklist for Memora. Replace the bracketed institutional details before submitting.

---

# Part I — Project Report

## Title Page

**Project Title:** Memora — Memory & Performance Engineering Workbench  
**Department:** Computer Science and Engineering (Artificial Intelligence and Machine Learning)  
**Institution:** [College / University Name]  
**Academic Year:** [Academic Year]  
**Submitted by:** [Student Name(s) and USN(s)]  
**Project Guide:** [Guide Name and Designation]

## Abstract

Memora is a browser-based C/C++ engineering workbench designed to help learners inspect program structure, understand memory organization, and investigate potential memory-management and performance concerns. The system combines a native analyzer built on the Clang/LLVM compiler infrastructure, a browser interface, a FastAPI service layer, a C++ memory-layout component, and a separately isolated C++17 compile-and-run service.

The project-analysis workflow uses compiler-generated Abstract Syntax Tree (AST) information rather than relying only on text matching. It extracts structural information such as records, fields, functions, variables, namespaces, inheritance, function relationships, and selected pointer and allocation patterns. The analyzer produces structured report data that the browser interface can present for exploration. The memory-layout component helps explain field offsets, alignment, padding, and aggregate size for supported declarations. The compile-and-run service provides a separate execution workflow for submitted C++17 programs using restricted Docker containers.

Memora is intended as an educational engineering aid. Its static findings identify potential issues and provide evidence for further investigation; they are not proof that a defect occurs at runtime. The project therefore distinguishes static AST evidence from runtime execution results and documents the limits of each component.

## 1. Introduction

C and C++ expose important systems-programming concepts, including object layout, alignment, pointers, allocation, lifetime, and function relationships. These concepts can be difficult to understand by reading source code alone. Memora brings several forms of inspection into one workbench so that a learner can connect source-level constructs with compiler-derived structure and memory-related observations.

The project focuses on practical exploration of C/C++ programs. It combines a native compiler-based analysis engine with a browser interface and supporting services. The result is a workbench for examining code, viewing structured reports, and experimenting with C++17 programs.

## 2. Problem Statement

Students often use separate tools to inspect source code, reason about object layout, identify possible pointer and allocation problems, and compile small programs. The information is fragmented, and simple text-based inspection cannot reliably represent the structure understood by a C++ compiler. A unified educational workbench can make these concepts easier to explore while clearly communicating the limits of static analysis.

## 3. Objectives

- Build a browser-accessible workbench for C/C++ engineering exploration.
- Use Clang/LLVM AST information for compiler-aware project inspection.
- Present record and field layout information, including size, alignment, offsets, and padding where supported.
- Extract function profiles, call relationships, recursion indicators, and complexity-related metrics.
- Identify selected allocation, release, pointer, and lifetime risk patterns.
- Represent analysis output as structured reports suitable for browsing and preservation.
- Provide a separate restricted C++17 compile-and-run workflow.
- Explain static-analysis evidence and limitations rather than presenting potential findings as confirmed runtime defects.

## 4. Scope

The implemented workbench includes a memory-layout component, a native Clang-based project analyzer, function and call-graph reporting, selected memory and pointer analysis, a browser workspace, report viewing and local report persistence, and a Docker-backed C++17 compile-and-run API.

The analyzer supports the constructs and cases implemented in the current codebase. It should not be described as a complete implementation of every C++ language rule or every possible ownership and lifetime proof.

## 5. System Architecture

**Browser layer:** HTML, CSS, and JavaScript provide the workbench pages, project selection, analysis controls, report presentation, and C++ runner interface. Browser IndexedDB is used for local report persistence.

**API layer:** FastAPI exposes backend operations and coordinates project-analysis requests. It applies request validation and execution limits.

**Native analysis layer:** The Clang/LLVM-based C++ analyzer consumes source files using compiler AST information and emits structured analysis data. It extracts program entities and relationships, and reports selected static memory and pointer indicators.

**Memory-layout component:** The C++ engine calculates layout information for supported declarations, including field placement, alignment, padding, and aggregate size.

**Compile-and-run service:** A separate FastAPI workflow compiles submitted C++17 source files and runs them in restricted Docker containers. GitHub Pages hosts the static frontend; it does not host or execute the native analyzer or Docker service.

### Architecture flow

1. The user opens the browser workbench and selects a C/C++ project.
2. The frontend submits the selected source files to the configured analysis backend.
3. The backend invokes the native Clang analyzer.
4. The analyzer returns structured compiler-derived entities, relationships, metrics, and static findings.
5. The frontend renders the report for inspection and local preservation.
6. The separate C++ runner accepts source files and standard input, compiles the program, and returns diagnostics, output, and execution status.

## 6. Main Modules

### 6.1 Memory Layout Analysis

This module explains how supported records are arranged in memory. It reports properties such as field offsets, alignment, padding, and total aggregate size. The results help learners understand why declaration order and alignment requirements can affect object size.

### 6.2 Clang/LLVM Project Analysis

The native analyzer uses compiler AST traversal to identify program constructs and relationships. Its output includes record and field information, functions, variables, namespaces, inheritance and type dependencies, and compiler configuration information where available.

### 6.3 Function and Call-Graph Analysis

The analyzer records function profiles and call relationships. It provides selected complexity and recursion indicators to help users understand how functions are connected within a project.

### 6.4 Memory and Pointer Analysis

The analyzer recognizes selected allocation and release operations and reports potential memory-management and pointer-lifetime risks. Findings are static indicators derived from source analysis. A warning should be reviewed in context and is not automatically proof of a runtime failure.

### 6.5 Browser Workspace and Reports

The web interface provides project loading and analysis pages, report presentation, and local preservation of generated reports. The report view is intended to make structured analysis easier to navigate.

### 6.6 C++17 Compile-and-Run

The separate runner compiles submitted C++17 files and executes the resulting program in a restricted Docker container. The service applies resource and time limits and returns compiler diagnostics, standard output, standard error, and exit information. This is distinct from the static Clang project-analysis workflow.

## 7. Technology Stack

- C++17 for native engineering components and analysis logic.
- LLVM and Clang for compiler AST-based source analysis.
- CMake for native build configuration.
- Python and FastAPI for backend APIs.
- HTML, CSS, and JavaScript for the browser interface.
- IndexedDB for local report persistence in the browser.
- Docker for restricted C++17 compilation and execution.
- Git and GitHub for version control and collaboration.
- GitHub Actions and GitHub Pages for static frontend deployment.

## 8. Security and Operational Considerations

The compile-and-run service executes user-submitted code and must be treated as a sensitive service. Its documented deployment model uses a dedicated Linux virtual machine and restricted containers. Docker containers share the host kernel, and access to the Docker daemon is highly privileged. The backend deployment guide therefore recommends a dedicated disposable VM, HTTPS, firewall restrictions, request limiting, authentication and abuse controls, monitoring, and stronger isolation such as gVisor or Firecracker before public exposure.

GitHub Pages serves only the static web frontend. The analysis API and compile-and-run API must be hosted separately and configured with the appropriate frontend origin.

## 9. Results and Validation Record

The project has reached a deployed implementation stage. The latest recorded automated validation before finalization reported 22/22 native C++ tests and 34/34 backend API tests passing. The GitHub Pages deployment workflow also completed successfully for the latest recorded deployment.

These are historical validation results from the development process, not a claim that every possible C++ program or deployment environment has been verified. No additional test run is required for this final documentation pass.

## 10. Limitations

- The memory-layout component supports the declarations and types implemented in the current engine; it is not a replacement for every target compiler's complete ABI implementation.
- The analyzer does not implement the entire C++ language or prove all possible ownership, aliasing, concurrency, or lifetime properties.
- Static warnings are potential indicators and can require manual interpretation.
- Static AST metrics are not runtime CPU profiling or runtime memory measurements.
- The compile-and-run service requires a separately deployed backend; GitHub Pages alone cannot provide compilation or execution.
- The Docker runner has an explicit security boundary and should not be exposed as an unrestricted public execution service.

## 11. Future Enhancements

Possible future work includes broader C++ language coverage, deeper interprocedural ownership and lifetime reasoning, optional AddressSanitizer and UndefinedBehaviorSanitizer integration, runtime profiling, richer graph visualizations, and stronger execution isolation for hosted compile-and-run workloads.

## 12. Conclusion

Memora brings compiler-aware C/C++ project inspection, memory-layout exploration, selected memory and pointer risk analysis, structured browser reports, and a restricted C++17 execution workflow into one educational workbench. Its main contribution is the integration of these engineering views and the explicit separation of static evidence from runtime execution. The project provides a foundation for students to explore how C/C++ programs are structured and how memory-related concerns can be investigated.

## References

1. LLVM Project documentation: https://llvm.org/docs/
2. Clang documentation: https://clang.llvm.org/docs/
3. CMake documentation: https://cmake.org/documentation/
4. FastAPI documentation: https://fastapi.tiangolo.com/
5. Docker documentation: https://docs.docker.com/
6. Python documentation: https://docs.python.org/3/

---

# Part II — Live Demonstration Script (5–7 minutes)

## Before the demonstration

- Open the deployed application: https://ouramcproject.github.io/Memora/
- Ensure the analysis backend is running and the frontend is configured with its reachable API URL.
- Keep one small C++ project ready with multiple source files if possible.
- Keep one standalone C++17 example ready for the runner.
- Do not expose API secrets, VM credentials, or private configuration during the demo.

## Demonstration sequence

**1. Introduction (30 seconds)**  
“Memora is a Memory & Performance Engineering Workbench for C/C++. It combines compiler-based project analysis, memory-layout exploration, structured reports, and a separate restricted C++17 runner.”

**2. Show the workbench (45 seconds)**  
Open the landing/workbench page and identify the main analysis and runner areas. Explain that GitHub Pages hosts the frontend while analysis and execution are provided by separately hosted backend services.

**3. Load a C++ project (45 seconds)**  
Open the project analyzer and select the prepared C/C++ source files. Explain that the project workflow uses the Clang/LLVM analyzer rather than relying only on text matching.

**4. Run project analysis and inspect the report (2 minutes)**  
Start analysis. Walk through the available report sections: records and fields, functions and function profiles, call relationships, variables, namespaces or inheritance where present, and memory/pointer findings. Explain one finding carefully as a potential static indicator, not a guaranteed runtime defect.

**5. Explain memory layout (45 seconds)**  
Use a small structure example to explain field offsets, alignment, padding, and total size. Emphasize that layout depends on target/compiler ABI and on the supported types.

**6. Show report preservation (30 seconds)**  
Show the generated report and, if available in the current browser session, demonstrate that it can be revisited from local browser storage.

**7. Show C++17 runner (1 minute)**  
Open the runner, submit a small program, and explain the distinction between compilation diagnostics and program output. Mention that execution is performed by a separate restricted backend, not by GitHub Pages.

**8. Close (30 seconds)**  
“Memora connects source-level C++ structures with compiler-derived analysis and memory concepts. It is designed as an educational workbench, and its reports clearly distinguish static findings from runtime evidence.”

## Suggested compact C++ example

Use this only as a prepared demonstration input; it is not a claim that every analysis section will produce a finding for this exact program.

    #include <iostream>
    #include <memory>
    #include <string>
    #include <vector>

    struct Student {
        int id;
        double score;
        char grade;
    };

    int sum(const std::vector<int>& values) {
        int total = 0;
        for (int value : values) {
            total += value;
        }
        return total;
    }

    int main() {
        Student student{101, 91.5, 'A'};
        auto values = std::make_unique<std::vector<int>>(
            std::initializer_list<int>{10, 20, 30}
        );

        std::cout << student.id << " "
                  << student.score << " "
                  << student.grade << "\n";
        std::cout << "Total: " << sum(*values) << "\n";
        return 0;
    }

---

# Part III — Viva / Review Preparation

**What problem does Memora address?**  
It brings C/C++ structure inspection, memory-layout exploration, selected static memory-risk analysis, and a C++17 execution workflow into one educational workbench.

**Why use Clang/LLVM AST instead of only regular expressions?**  
An AST represents source code as compiler-understood declarations and expressions. It is more structurally reliable than matching text patterns, although analysis coverage still depends on the implemented visitors and rules.

**What is memory alignment?**  
Alignment is the requirement that objects of a type be placed at addresses satisfying a particular boundary. Compilers may insert padding to satisfy alignment.

**What is structure padding?**  
Padding is unused space inserted between or after members so that alignment requirements are met.

**What is a call graph?**  
A call graph represents functions as nodes and calls between functions as directed relationships.

**Does a static pointer warning prove a crash or memory leak?**  
No. It is a potential issue inferred from static source evidence and must be reviewed in context. Runtime behavior depends on actual execution paths and inputs.

**Does GitHub Pages run the C++ analyzer?**  
No. GitHub Pages serves static frontend files. The Clang analyzer and C++ runner require separately hosted backend services.

**Why use Docker for the C++ runner?**  
It provides a separate containerized execution environment with resource and time restrictions. It is not a complete security boundary by itself; the deployment guide requires a dedicated VM and additional hardening for public use.

**What is the difference between static analysis and runtime execution?**  
Static analysis inspects program structure without executing the analyzed project. Runtime execution compiles and runs a program for a particular input and observes its output and exit behavior.

**What are the main future improvements?**  
Broader language coverage, stronger interprocedural lifetime analysis, sanitizer integration, runtime profiling, richer visualizations, and stronger execution isolation.

---

# Part IV — Final Submission Checklist

Fill the institutional details and complete the following before handing in:

- [ ] Replace all bracketed title-page placeholders with the correct college, academic year, student names/USNs, and guide details.
- [ ] Confirm the project title and team details match the college submission format.
- [ ] Add actual application screenshots to the report or presentation; do not use mock screenshots.
- [ ] Include the GitHub repository URL: https://github.com/ouramcproject/Memora
- [ ] Include the deployed frontend URL: https://ouramcproject.github.io/Memora/
- [ ] Include the backend deployment details only if the evaluator is authorized to receive them; never include credentials or secrets.
- [ ] Keep the report's limitations and static-analysis caveats intact.
- [ ] Prepare the demonstration project files locally.
- [ ] Ensure the demo backend is reachable from the demonstration machine before the review.
- [ ] Save a copy of the report, presentation, source repository, and any required college forms in the submission location.
- [ ] Follow the college's required report format, page count, citation style, and file naming rules.

**Submission note:** Do not claim that the system performs complete C++ verification, proves runtime safety, or provides unrestricted public code execution. Describe the implemented scope accurately.
