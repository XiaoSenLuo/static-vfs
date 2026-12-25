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

# The library is static, so VFS_SYSCALL_RETARGET is fixed when it is built.
# To exercise the retarget layer without changing the default build, build an
# explicit variant: a separately generated config header with the option on,
# and a static library for src/vfs_calls.c compiled against it. Its vfs_*
# references are satisfied by the main library at final link time.
if(NOT VFS_SYSCALL_RETARGET)
    set(VFS_SYSCALL_RETARGET 1)
    set(VFS_SYSCALL_ALIAS 0)
    configure_file("${CMAKE_SOURCE_DIR}/include/vfs/vfs_config.h.in"
        "${CMAKE_CURRENT_BINARY_DIR}/vfs_syscalls_config/vfs/vfs_config.h" @ONLY)

    add_library(vfs_syscalls_layer STATIC ${CMAKE_SOURCE_DIR}/src/vfs_calls.c)
    target_include_directories(vfs_syscalls_layer
        PUBLIC
            ${CMAKE_CURRENT_BINARY_DIR}/vfs_syscalls_config
            ${CMAKE_SOURCE_DIR}/include
        PRIVATE
            ${CMAKE_SOURCE_DIR}/src
    )
    target_compile_options(vfs_syscalls_layer PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra>)

    vfs_add_test(test_syscalls)
    target_link_libraries(test_syscalls PRIVATE vfs_syscalls_layer)
endif()
