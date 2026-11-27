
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

