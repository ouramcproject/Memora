
cmake_minimum_required(VERSION 3.20)

project(Memora
    VERSION 0.1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(memora_core
    engine/src/engine.cpp
    engine/src/memory_layout.cpp
)

target_include_directories(memora_core
    PUBLIC
        engine/include
)

add_executable(memora_cli
    engine/src/main.cpp
)

target_link_libraries(memora_cli
    PRIVATE
        memora_core
)

enable_testing()

add_executable(memora_tests
    engine/tests/test_engine.cpp
)

target_link_libraries(memora_tests
    PRIVATE
        memora_core
)

add_test(
    NAME MemoraEngineTests
    COMMAND memora_tests
)

# WebAssembly frontend bridge
if(EMSCRIPTEN)
    add_executable(memora_wasm
        wasm/bindings.cpp
    )

    target_link_libraries(memora_wasm
        PRIVATE
            memora_core
    )

    set_target_properties(memora_wasm PROPERTIES
        OUTPUT_NAME "memora"
        SUFFIX ".js"
    )

    target_link_options(memora_wasm
        PRIVATE
            "--bind"
            "-sMODULARIZE=1"
            "-sEXPORT_NAME=createMemoraModule"
            "-sALLOW_MEMORY_GROWTH=1"
            "-sENVIRONMENT=web"
    )

    set_target_properties(memora_wasm PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_SOURCE_DIR}/web"
    )
endif()
# Native Clang-based C/C++ code understanding frontend.
# Kept separate from the Emscripten/WASM build.
if(NOT EMSCRIPTEN)

    find_package(LLVM REQUIRED CONFIG)

    find_package(Clang REQUIRED CONFIG
        PATHS "${LLVM_DIR}/../clang"
    )

    add_executable(memora_analyze
        compiler/clang_frontend/main.cpp
    )

    target_include_directories(memora_analyze SYSTEM PRIVATE
        ${LLVM_INCLUDE_DIRS}
        ${CLANG_INCLUDE_DIRS}
    )

    target_link_libraries(memora_analyze PRIVATE
        clang-cpp
        LLVM
    )

    target_compile_features(memora_analyze PRIVATE
        cxx_std_17
    )

    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    add_test(
        NAME MemoraClangAnalyzerTests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/test_clang_analyzer.py
            $<TARGET_FILE:memora_analyze>
            ${CMAKE_SOURCE_DIR}/tests/fixtures/analyzer_sample.cpp
    )

    add_test(
        NAME MemoraClangMultiFileTests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/test_clang_multifile.py
            $<TARGET_FILE:memora_analyze>
            ${CMAKE_SOURCE_DIR}/tests/fixtures/multifile/module_a.cpp
            ${CMAKE_SOURCE_DIR}/tests/fixtures/multifile/module_b.cpp
    )

    add_test(
        NAME MemoraClangCompilerFlagsTests
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/test_clang_compiler_flags.py
            $<TARGET_FILE:memora_analyze>
            ${CMAKE_SOURCE_DIR}/tests/fixtures/compiler_flags.cpp
    )

endif()


add_test(
    NAME MemoraDependencyGraphTests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_dependency_graph.py
)
