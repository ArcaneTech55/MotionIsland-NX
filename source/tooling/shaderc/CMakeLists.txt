# Offline shader compiler: the console's Tint + uam on the PC (see main.cpp).
#   cmake -S source/tooling/shaderc -B <dir> -G Ninja -DWS=<staged workspace, e.g. build/ws-wsr> ...
cmake_minimum_required(VERSION 3.20)
project(shaderc_nx C CXX)
set(CMAKE_CXX_STANDARD 20)
# DAWN: github.com/google/dawn at 80ee0043018a51532ea0fa2e77496cc66634157e (src/tint, src/utils, include) with the Tint edits
# of the workspace's builder/prepare-deko.py
set(D ${DAWN})
add_subdirectory(${WS}/switch/uam uam)
target_compile_options(uamlib PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/shim/win.h)
file(GLOB_RECURSE TINT ${D}/src/tint/api/*.cc ${D}/src/tint/utils/*.cc ${D}/src/tint/lang/core/*.cc ${D}/src/tint/lang/wgsl/*.cc
     ${D}/src/tint/lang/glsl/*.cc ${D}/src/tint/lang/null/*.cc)
list(FILTER TINT EXCLUDE REGEX "_(test|bench|fuzz|fuzzer|posix|linux|mac|other)\\.cc$|/(cmd|binary|protos|ls|validate|command|socket|file|bytes_fuzz)/|main\\.cc$|helper_test")
add_library(tintnx STATIC ${TINT})
target_include_directories(tintnx PUBLIC ${D} ${D}/include ${CMAKE_CURRENT_SOURCE_DIR}/shim ${WS}/build/dawn-switch-deko/gen ${WS}/build/dawn-switch-deko/gen/include)
target_compile_definitions(tintnx PUBLIC TINT_BUILD_GLSL_WRITER=1 TINT_BUILD_WGSL_READER=1 TINT_BUILD_WGSL_WRITER=1 TINT_BUILD_NULL_WRITER=1
  TINT_BUILD_HLSL_WRITER=0 TINT_BUILD_MSL_WRITER=0 TINT_BUILD_SPV_READER=0 TINT_BUILD_SPV_WRITER=0 TINT_BUILD_GLSL_VALIDATOR=0 TINT_BUILD_SYNTAX_TREE_WRITER=0
  TINT_BUILD_IR_BINARY=0 TINT_BUILD_TINTD=0 TINT_BUILD_IS_WIN=1 TINT_BUILD_IS_LINUX=0 TINT_BUILD_IS_MAC=0 TINT_ENABLE_BREAK_IN_DEBUGGER=0 TINT_ENABLE_IR_VALIDATION=0 NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(tintnx PRIVATE -w -O1 "SHELL:-include cstdlib")
add_executable(shaderc_nx main.cpp ${XXH}/xxhash.c ${WS}/switch/deko/shader_translate.cpp ${WS}/switch/deko/dksh_file.cpp)
target_include_directories(shaderc_nx PRIVATE ${WS}/switch/deko ${WS}/switch/uam ${XXH} ${ZLIB_INC})
target_compile_options(shaderc_nx PRIVATE -w -O1)
target_link_libraries(shaderc_nx PRIVATE tintnx uamlib -lpthread -Wl,--stack,67108864 ${ZLIB_LIB})
