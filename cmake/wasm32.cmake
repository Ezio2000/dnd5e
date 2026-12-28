# Toolchain for WebAssembly without a C library: plain Clang and wasm-ld, no SDK needed.
#   cmake --preset wasm   or   cmake -B build/wasm -DCMAKE_TOOLCHAIN_FILE=cmake/wasm32.cmake
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR wasm32)

find_program(DND_WASM_CLANG NAMES clang-22 clang-21 clang-20 clang-19 clang REQUIRED)
set(CMAKE_C_COMPILER "${DND_WASM_CLANG}")
set(CMAKE_C_COMPILER_TARGET wasm32-unknown-unknown)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# The linker and the archiver that belong to this Clang, wherever they are installed.
get_filename_component(DND_CLANG_REAL "${DND_WASM_CLANG}" REALPATH)
get_filename_component(DND_CLANG_DIR "${DND_CLANG_REAL}" DIRECTORY)
string(REGEX MATCH "-[0-9]+$" DND_CLANG_SUFFIX "${DND_WASM_CLANG}")
find_program(DND_WASM_AR NAMES llvm-ar llvm-ar${DND_CLANG_SUFFIX} HINTS "${DND_CLANG_DIR}" REQUIRED)
find_program(DND_WASM_RANLIB NAMES llvm-ranlib llvm-ranlib${DND_CLANG_SUFFIX} HINTS "${DND_CLANG_DIR}" REQUIRED)
find_program(DND_WASM_LD NAMES wasm-ld wasm-ld${DND_CLANG_SUFFIX} HINTS "${DND_CLANG_DIR}" REQUIRED)
set(CMAKE_AR "${DND_WASM_AR}")
set(CMAKE_RANLIB "${DND_WASM_RANLIB}")
set(CMAKE_EXECUTABLE_SUFFIX_C .wasm)
set(CMAKE_C_LINK_FLAGS "-fuse-ld=${DND_WASM_LD} -nostdlib")
