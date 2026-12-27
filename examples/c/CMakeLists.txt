# The examples see only the public header. It is C99: no C23 needed on this side.
add_executable(example_skirmish skirmish.c)
target_link_libraries(example_skirmish PRIVATE dnd5e)
set_target_properties(example_skirmish PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
