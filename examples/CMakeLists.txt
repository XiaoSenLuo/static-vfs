add_executable(multi_backend multi_backend/main.c)
target_link_libraries(multi_backend PRIVATE vfs)
target_compile_options(multi_backend PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra>)
