# The tests look inside the engine, so they build against its private headers.
function(dnd_test_program name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE dnd5e dnd5e_flags)
  target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
endfunction()

dnd_test_program(unit unit.c)
add_test(NAME unit COMMAND unit)

dnd_test_program(grid grid.c)
target_link_libraries(grid PRIVATE m)
add_test(NAME grid COMMAND grid)

dnd_test_program(soak soak.c)
add_test(NAME soak COMMAND soak --games 8 --steps 300)
add_test(NAME soak.bg3_house COMMAND soak --games 8 --steps 300 --bg3_house)

dnd_test_program(scenario scenario.c)
file(GLOB SCENARIOS CONFIGURE_DEPENDS scenarios/*.txt)
foreach(file ${SCENARIOS})
  get_filename_component(name ${file} NAME_WE)
  add_test(NAME scenario.${name} COMMAND scenario ${file})
endforeach()
# Everything once more on hexagons and without a grid, except for the scripts that are broken on purpose.
list(FILTER SCENARIOS EXCLUDE REGEX broken_rules)
foreach(grid hex hex_flat free)
  add_test(NAME scenarios.on_${grid} COMMAND scenario --on ${grid} ${SCENARIOS})
endforeach()
# ... and by the bundled house rules.
add_test(NAME scenarios.bg3_house COMMAND scenario --bg3_house ${SCENARIOS})
add_test(NAME scenarios.bg3_house_on_free COMMAND scenario --bg3_house --on free ${SCENARIOS})

dnd_test_program(fuzz fuzz.c)
add_test(NAME fuzz.requests COMMAND fuzz requests --runs 400)
add_test(NAME fuzz.content COMMAND fuzz content --runs 2000)
add_test(NAME fuzz.saves COMMAND fuzz saves --runs 60)

# Frontends may be written in older C or in C++.
add_executable(header_c99 header_c99.c)
target_link_libraries(header_c99 PRIVATE dnd5e)
target_compile_options(header_c99 PRIVATE -Wall -Wextra -Wpedantic -Werror)
set_target_properties(header_c99 PROPERTIES C_STANDARD 99)
add_test(NAME header.c99 COMMAND header_c99)
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
  enable_language(CXX)
  add_executable(header_cxx11 header_cxx11.cpp)
  target_link_libraries(header_cxx11 PRIVATE dnd5e)
  target_compile_options(header_cxx11 PRIVATE -Wall -Wextra -Wpedantic -Werror)
  set_target_properties(header_cxx11 PROPERTIES CXX_STANDARD 11 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
  add_test(NAME header.cxx11 COMMAND header_cxx11)
endif()

add_test(NAME example.skirmish COMMAND example_skirmish 7)
