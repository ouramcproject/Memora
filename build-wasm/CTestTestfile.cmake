# CMake generated Testfile for 
# Source directory: /home/mithun/Memora
# Build directory: /home/mithun/Memora/build-wasm
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test([=[MemoraEngineTests]=] "/home/mithun/tools/emsdk/node/24.19.0_64bit/bin/node" "/home/mithun/Memora/build-wasm/memora_tests.js")
set_tests_properties([=[MemoraEngineTests]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/mithun/Memora/CMakeLists.txt;43;add_test;/home/mithun/Memora/CMakeLists.txt;0;")
