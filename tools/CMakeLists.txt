# grimc checks content packs, dnd5e-cli runs a session over stdin/stdout.
add_executable(grimc grimc.c)
add_executable(dnd5e-cli dnd5e.c)
foreach(tool grimc dnd5e-cli)
  target_link_libraries(${tool} PRIVATE dnd5e dnd5e_flags)
  set_target_properties(${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endforeach()
