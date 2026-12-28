# grimc checks content packs, dnd5e-cli runs a session over stdin/stdout.
add_executable(grimc grimc.c)
add_executable(dnd5e-cli dnd5e.c)
foreach(tool grimc dnd5e-cli)
  target_link_libraries(${tool} PRIVATE dnd5e dnd5e_flags)
  set_target_properties(${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endforeach()

# Reads the compiler's own tables, so it needs the private headers.
add_executable(grimdoc grimdoc.c)
target_link_libraries(grimdoc PRIVATE dnd5e dnd5e_flags)
target_include_directories(grimdoc PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(grimdoc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
