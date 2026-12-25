# Host-only test suite. Links the library against the POSIX os-hook
# implementation (winpthreads on Windows) and exercises the same semantics
# as the ESP-IDF vfs test_apps.

find_package(Threads REQUIRED)

add_library(test_drv STATIC test_drv.c)
target_link_libraries(test_drv
    PUBLIC vfs Threads::Threads
)
target_include_directories(test_drv
    PUBLIC
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src   # internal headers (get_vfs_for_path etc.)
        ${CMAKE_SOURCE_DIR}/os/posix
)

function(vfs_add_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE test_drv)
    target_compile_options(${name} PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra>)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

vfs_add_test(test_pool)
vfs_add_test(test_paths)
vfs_add_test(test_fd)
vfs_add_test(test_open)
vfs_add_test(test_minified)
vfs_add_test(test_select)
vfs_add_test(test_eventfd)
vfs_add_test(test_nullfs)
