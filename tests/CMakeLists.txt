# The tests look inside the engine, so they build against its private headers.
function(dnd_test_program name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE dnd5e dnd5e_flags)
  target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src)
endfunction()

dnd_test_program(soak soak.c)
add_test(NAME soak COMMAND soak --games 8 --steps 300)
