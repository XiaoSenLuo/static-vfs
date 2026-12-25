cmake_minimum_required(VERSION 3.21)

project(static-vfs
    VERSION 1.0.0
    DESCRIPTION "ESP-IDF VFS extracted into a standalone, allocation-free library with pluggable OS hooks"
    LANGUAGES C
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
if(BUILD_TESTING)
    include(CTest)
endif()

set(VFS_MAX_COUNT 8 CACHE STRING "Maximum number of registered virtual filesystems")
set(VFS_PATH_MAX 15 CACHE STRING "Maximum length of a path prefix (excluding terminator)")

option(VFS_SUPPORT_IO "Provide basic I/O functions" ON)
option(VFS_SUPPORT_DIR "Provide directory related functions" ON)
option(VFS_SUPPORT_SELECT "Provide select function" ON)
option(VFS_SUPPORT_EVENTFD "Provide event fd function" ${VFS_SUPPORT_SELECT})
# MinGW-w64 has no termios header; default to OFF there (a minimal fallback
# struct is provided in the headers if the option is forced ON).
if(WIN32 AND NOT CMAKE_CROSSCOMPILING)
    option(VFS_SUPPORT_TERMIOS "Provide termios.h functions" OFF)
else()
    option(VFS_SUPPORT_TERMIOS "Provide termios.h functions" ON)
endif()

option(VFS_SYSCALL_RETARGET "Retarget libc syscall names (open/read/..., newlib _open_r/...) onto the VFS" OFF)
option(VFS_SYSCALL_ALIAS "Define retargeted names with __attribute__((alias)) instead of forwarder functions (GCC/Clang only)" OFF)

set(VFS_SELECT_MAX_CONCURRENT 1 CACHE STRING "Number of concurrent vfs_select() calls supported by the static pool")
set(VFS_DIR_MAX 8 CACHE STRING "Maximum number of simultaneously open directory streams")
set(VFS_EVENTFD_MAX_FDS 5 CACHE STRING "Maximum number of eventfds")
set(VFS_EVENTFD_SELECT_ARGS_MAX 64 CACHE STRING "Maximum number of pending eventfd select registrations")
set(VFS_SEMIHOSTFS_MAX_MOUNT_POINTS 1 CACHE STRING "Maximum number of semihosting mount points")
set(VFS_SEMIHOSTFS_MAX_DIRS 4 CACHE STRING "Maximum number of simultaneously open semihosting directories")

option(VFS_BUILD_EXAMPLES "Build the bundled examples" ON)
option(VFS_BUILD_POSITION_INDEPENDENT_CODE "Build code with position independent configuration" OFF)
option(VFS_OS_FREERTOS "Build the FreeRTOS os-hook reference implementation" OFF)
option(VFS_OS_THREADX "Build the ThreadX os-hook reference implementation" OFF)
option(VFS_OS_UNIX "Build the posix api os-hook reference implementation" ON)
set(VFS_OS_FREERTOS_INCLUDE_DIR "" CACHE PATH "FreeRTOS include directory (falls back to stubs for type-checking)")
set(VFS_OS_THREADX_INCLUDE_DIR "" CACHE PATH "ThreadX include directory (falls back to stubs for type-checking)")

if(NOT VFS_SUPPORT_SELECT)
    set(VFS_SUPPORT_EVENTFD OFF CACHE BOOL "" FORCE)
endif()

if(VFS_SYSCALL_ALIAS AND (WIN32 AND NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang"))
    # Alias targets live in another translation unit of the same object set;
    # PE/COFF linkers and MSVC do not support that reliably.
    message(WARNING "static-vfs: VFS_SYSCALL_ALIAS needs GCC/Clang; using forwarder definitions instead")
    set(VFS_SYSCALL_ALIAS OFF CACHE BOOL "" FORCE)
endif()

# Kconfig-style dependencies
if(NOT VFS_SUPPORT_IO)
    set(VFS_SUPPORT_DIR OFF CACHE BOOL "" FORCE)
    set(VFS_SUPPORT_SELECT OFF CACHE BOOL "" FORCE)
    set(VFS_SUPPORT_TERMIOS OFF CACHE BOOL "" FORCE)
endif()
if(NOT VFS_SUPPORT_DIR AND VFS_SUPPORT_SELECT)
    message(STATUS "static-vfs: SELECT requires DIR support only via drivers; kept as configured")
endif()
if(VFS_SYSCALL_RETARGET AND NOT VFS_SUPPORT_IO)
    message(WARNING "static-vfs: VFS_SYSCALL_RETARGET requires VFS_SUPPORT_IO; disabling")
    set(VFS_SYSCALL_RETARGET OFF CACHE BOOL "" FORCE)
endif()

# Probe whether the toolchain's <dirent.h>/<termios.h> are actually usable:
# bare-metal newlib (arm-none-eabi) ships headers that fail with #error or
# include a missing sys/termios.h. When unavailable, the headers provide
# minimal `struct dirent` / `struct termios` fallbacks.
include(CheckCSourceCompiles)
set(CMAKE_REQUIRED_QUIET ON)
check_c_source_compiles(
    "#include <dirent.h>
int main(void) { struct dirent d; d.d_name[0] = 0; return d.d_name[0]; }"
    VFS_HAVE_DIRENT_H)
if(NOT VFS_HAVE_DIRENT_H)
    message(STATUS "static-vfs: <dirent.h> not usable - using built-in struct dirent")
endif()

check_c_source_compiles(
    "#include <sys/termios.h>
int main(void) { struct termios t; return (int) t.c_iflag; }"
    VFS_HAVE_TERMIOS_SYS_H)
if(VFS_HAVE_TERMIOS_SYS_H)
    set(VFS_HAVE_TERMIOS_ROOT_H OFF)
else()
    check_c_source_compiles(
        "#include <termios.h>
int main(void) { struct termios t; return (int) t.c_iflag; }"
        VFS_HAVE_TERMIOS_ROOT_H)
    if(NOT VFS_HAVE_TERMIOS_ROOT_H)
        message(STATUS "static-vfs: no usable <termios.h> - using built-in struct termios")
    endif()
endif()

# newlib-family toolchains ship <sys/reent.h>; MinGW/glibc do not. Gates the
# _open_r/_write_r/... adapter layer in src/vfs_calls.c.
check_c_source_compiles(
    "#include <sys/reent.h>
int main(void) { struct _reent *r = 0; (void) r; return 0; }"
    VFS_HAVE_SYS_REENT_H)
if(VFS_HAVE_SYS_REENT_H)
    message(STATUS "static-vfs: <sys/reent.h> found - newlib _xxx_r retarget available")
endif()

# Generate the config header only after all probes above ran: they populate
# cache variables the template consumes, and doing it earlier would emit
# stale values on the first configure.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/include/vfs/vfs_config.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/include/vfs/vfs_config.h" @ONLY)

set(VFS_SOURCES
    src/vfs.c
    src/vfs_calls.c
    src/vfs_err.c
    src/vfs_nullfs.c
    src/vfs_semihost.c
)
set(VFS_HEADERS
    include/vfs/vfs.h
    include/vfs/vfs_err.h
    include/vfs/vfs_null.h
    include/vfs/vfs_ops.h
    include/vfs/vfs_os_hook.h
    include/vfs/vfs_semihost.h
)

set(VFS_EVENTFD_SOURCES src/vfs_eventfd.c)
set(VFS_EVENTFD_HEADERS include/vfs/vfs_eventfd.h)

add_library(vfs STATIC ${VFS_SOURCES})
add_library(static-vfs::vfs ALIAS vfs)

if(VFS_SUPPORT_EVENTFD)
    target_sources(vfs PRIVATE ${VFS_EVENTFD_SOURCES})
endif()
target_compile_features(vfs PUBLIC c_std_99)
set_target_properties(vfs PROPERTIES C_EXTENSIONS OFF)
if(VFS_BUILD_POSITION_INDEPENDENT_CODE)
    set_target_properties(vfs PROPERTIES POSITION_INDEPENDENT_CODE ON)
else()
    set_target_properties(vfs PROPERTIES POSITION_INDEPENDENT_CODE OFF)
endif()
target_include_directories(vfs
    PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(vfs PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Werror=implicit-function-declaration>
)

if(WIN32)
    # FD_ISSET/FD_SET come from winsock2 on MinGW; __WSAFDIsSet lives in ws2_32.
    target_link_libraries(vfs PUBLIC ws2_32)
endif()

if(VFS_SYSCALL_RETARGET AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    # Keep the syscall retarget object in the final link even when nothing
    # references a syscall name directly (same trick esp-idf uses).
    target_link_options(vfs PUBLIC "LINKER:-u,vfs_include_syscalls_impl")
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT WIN32)
    # Fail the build at link time if anything sneaks in a reference to a heap
    # allocator (belt and braces for the no-dynamic-memory requirement).
    target_link_options(vfs INTERFACE "LINKER:--gc-sections")
endif()


if(VFS_OS_THREADX AND CMAKE_CROSSCOMPILING)
    target_sources(vfs PRIVATE os/threadx/vfs_os_threadx.c)
    target_include_directories(vfs
        PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/os/threadx>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    if(NOT VFS_OS_THREADX_INCLUDE_DIR)
        target_include_directories(vfs PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/rtos_stubs/threadx)
    else()
        target_include_directories(vfs PRIVATE "${VFS_OS_THREADX_INCLUDE_DIR}")
    endif()
endif()
if(VFS_OS_FREERTOS AND CMAKE_CROSSCOMPILING)
    target_sources(vfs PRIVATE os/freertos/vfs_os_freertos.c)
    target_include_directories(vfs PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/os/freertos>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    if(NOT VFS_OS_FREERTOS_INCLUDE_DIR)
        # Type-check against minimal stubs (tests/rtos_stubs); this target
        # still cannot run without a real kernel.
        target_include_directories(vfs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/rtos_stubs/freertos)
    else()
        target_include_directories(vfs PRIVATE "${VFS_OS_FREERTOS_INCLUDE_DIR}")
    endif()

endif()
if(VFS_OS_UNIX AND NOT CMAKE_CROSSCOMPILING)
    find_package(Threads REQUIRED)
    target_sources(vfs PRIVATE os/posix/vfs_os_posix.c)
    target_link_libraries(vfs PUBLIC Threads::Threads)
    target_include_directories(vfs
        PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/os/posix>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
endif()

if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    add_subdirectory(tests)
endif()

if(VFS_BUILD_EXAMPLES AND NOT CMAKE_CROSSCOMPILING)
    add_subdirectory(examples)
endif()

# Multi-config aware per-config library directory (lib/Debug, lib/Release, ...)
install(TARGETS vfs
    EXPORT static-vfs_targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}/$<CONFIG>
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/$<CONFIG>
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}/$<CONFIG>
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(FILES ${VFS_HEADERS} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vfs)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/include/vfs/vfs_config.h" DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vfs)
if(VFS_SUPPORT_EVENTFD)
    install(FILES ${VFS_EVENTFD_HEADERS} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vfs)
endif()
if(VFS_OS_THREADX)
    install(FILES os/threadx/vfs_os_threadx.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vfs)
elseif(VFS_OS_FREERTOS)
    install(FILES os/freertos/vfs_os_freertos.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vfs)
else()
    install(FILES os/posix/vfs_os_posix.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/vfs)
endif()

set(VFS_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/static-vfs" CACHE STRING
    "Directory below prefix where the CMake package files are installed")

install(EXPORT static-vfs_targets
    FILE static-vfs_targets.cmake
    NAMESPACE static-vfs::
    DESTINATION ${VFS_CMAKE_INSTALL_DIR}
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/static-vfs-config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/static-vfs-config.cmake"
    INSTALL_DESTINATION ${VFS_CMAKE_INSTALL_DIR}
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/static-vfs-config-version.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/static-vfs-config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/static-vfs-config-version.cmake"
    DESTINATION ${VFS_CMAKE_INSTALL_DIR}
)

set(CPACK_PACKAGE_NAME "static-vfs")
set(CPACK_PACKAGE_VENDOR "static-vfs contributors")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY ${PROJECT_DESCRIPTION})
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_VERBATIM_VARIABLES YES)
include(CPack)
