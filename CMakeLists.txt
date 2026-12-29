cmake_minimum_required(VERSION 3.25)
project(dnd5e VERSION 1.0.0 LANGUAGES C DESCRIPTION "D&D 5e (SRD 5.2.1) rules engine")

# Bare WebAssembly (cmake/wasm32.cmake): one self-contained module instead of a library. Emscripten and WASI
# have a C library and build like any other platform.
if(CMAKE_SYSTEM_NAME STREQUAL "Generic" AND CMAKE_SYSTEM_PROCESSOR STREQUAL "wasm32")
  set(DND_BARE_WASM ON)
  set(DND_HOSTED OFF)
else()
  set(DND_BARE_WASM OFF)
  set(DND_HOSTED ON)
endif()

option(DND_BUILD_SHARED "Build a shared library in addition to the static one" OFF)
option(DND_BUILD_TOOLS "Build the command-line tools" ${DND_HOSTED})
option(DND_BUILD_TESTS "Build the test suite" ${DND_HOSTED})
option(DND_BUILD_EXAMPLES "Build the examples in C" ${DND_HOSTED})
option(DND_SANITIZE "AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(DND_WERROR "Treat warnings as errors" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if((CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 15)
   OR (CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 19))
  message(FATAL_ERROR "dnd5e uses C23 (#embed, constexpr): GCC >= 15 or Clang >= 19 is required")
endif()

set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

file(GLOB DND_CORE_SOURCES CONFIGURE_DEPENDS
  src/base/*.c src/lang/*.c src/content/*.c src/world/*.c src/rules/*.c src/rules/api/*.c src/engine/*.c src/api/*.c)
file(GLOB DND_CONTENT CONFIGURE_DEPENDS content/srd521/*.grim content/bg3_house/*.grim)

add_library(dnd5e_objects OBJECT ${DND_CORE_SOURCES})
target_include_directories(dnd5e_objects PUBLIC include PRIVATE src)
set_target_properties(dnd5e_objects PROPERTIES POSITION_INDEPENDENT_CODE ${DND_HOSTED} C_VISIBILITY_PRESET hidden)
# The packs are pulled in with #embed; recompile when they change.
set_source_files_properties(src/api/srd.c src/api/bg3_house.c PROPERTIES OBJECT_DEPENDS "${DND_CONTENT}"
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/content")
target_compile_options(dnd5e_objects PRIVATE "--embed-dir=${CMAKE_CURRENT_SOURCE_DIR}/content")

add_library(dnd5e_flags INTERFACE)
target_compile_options(dnd5e_flags INTERFACE -Wall -Wextra -Wpedantic -Wstrict-prototypes -Wvla
  -Wimplicit-fallthrough $<$<BOOL:${DND_WERROR}>:-Werror>)
if(DND_SANITIZE)
  target_compile_options(dnd5e_flags INTERFACE -fsanitize=address,undefined -fno-sanitize-recover=undefined
    -fno-omit-frame-pointer)
  target_link_options(dnd5e_flags INTERFACE -fsanitize=address,undefined)
endif()
target_link_libraries(dnd5e_objects PRIVATE dnd5e_flags)

if(DND_BARE_WASM)
  target_compile_definitions(dnd5e_objects PRIVATE DND_SHARED) # exports the public API
  target_compile_options(dnd5e_flags INTERFACE -ffreestanding -mbulk-memory)
  add_executable(dnd5e_wasm $<TARGET_OBJECTS:dnd5e_objects> src/platform/wasm.c)
  target_include_directories(dnd5e_wasm PRIVATE include src)
  target_link_libraries(dnd5e_wasm PRIVATE dnd5e_flags)
  # The stack comes first, so that an overflow traps instead of overwriting data.
  target_link_options(dnd5e_wasm PRIVATE -Wl,--no-entry -Wl,--export-dynamic -Wl,--stack-first
    -Wl,-z,stack-size=1048576 -Wl,--gc-sections $<$<CONFIG:Release,MinSizeRel>:-Wl,--strip-all>)
  set_target_properties(dnd5e_wasm PROPERTIES OUTPUT_NAME dnd5e C_VISIBILITY_PRESET hidden)
  add_custom_command(TARGET dnd5e_wasm POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:dnd5e_wasm> "${CMAKE_CURRENT_SOURCE_DIR}/bindings/js/dnd5e.wasm")
  return()
endif()

add_library(dnd5e STATIC $<TARGET_OBJECTS:dnd5e_objects> src/platform/native.c)
add_library(dnd5e::dnd5e ALIAS dnd5e)
target_include_directories(dnd5e PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(dnd5e PRIVATE $<BUILD_INTERFACE:dnd5e_flags>)

if(DND_BUILD_SHARED)
  add_library(dnd5e_shared SHARED $<TARGET_OBJECTS:dnd5e_objects> src/platform/native.c)
  target_include_directories(dnd5e_shared
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
  target_compile_definitions(dnd5e_objects PRIVATE DND_SHARED)
  target_link_libraries(dnd5e_shared PRIVATE $<BUILD_INTERFACE:dnd5e_flags>)
  set_target_properties(dnd5e_shared PROPERTIES OUTPUT_NAME dnd5e VERSION ${PROJECT_VERSION} SOVERSION 1)
  install(TARGETS dnd5e_shared EXPORT dnd5e)
endif()

# find_package(dnd5e) and target_link_libraries(... dnd5e::dnd5e)
include(GNUInstallDirs)
install(TARGETS dnd5e EXPORT dnd5e)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT dnd5e NAMESPACE dnd5e:: FILE dnd5eConfig.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/dnd5e)

if(DND_BUILD_TOOLS)
  add_subdirectory(tools)
endif()
if(DND_BUILD_EXAMPLES)
  add_subdirectory(examples/c)
endif()
if(DND_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
