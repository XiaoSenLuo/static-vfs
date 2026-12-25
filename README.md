# static-vfs

A standalone, **allocation-free** virtual filesystem layer extracted from
[ESP-IDF](https://github.com/espressif/esp-idf)'s `components/vfs`, detached
from the IDF framework:

- **No heap.** Every allocation of the original (VFS entries, minified ops
  structures, select contexts, eventfd control blocks, directory streams,
  semihosting dir handles) now comes from **static pools guarded by
  bitmaps**. All capacities are fixed at compile time.
- **No RTOS.** Locking, semaphores, critical sections and logging go through
  a caller-installed **os-hook table** (`vfs_os_hook_t`). Reference
  implementations are provided for POSIX/pthreads, FreeRTOS and ThreadX.
- **Standard CMake package** (`Ninja Multi-Config`-friendly, installable,
  `find_package(static_vfs)` consumable), cross-compilable with
  `arm-none-eabi-gcc` and other bare-metal toolchains.

Licensed Apache-2.0 (inherits ESP-IDF's licensing for the ported code).

## Layout

```
include/vfs/       public headers (vfs.h, vfs_ops.h, vfs_os_hook.h, ...)
src/               core (vfs.c), nullfs, eventfd, semihosting, static pools
os/posix|freertos|threadx   os-hook reference implementations
tests/             host test suite (POSIX hooks + winpthreads on Windows)
examples/multi_backend/     uart + ramfs + socket backends coexisting
cmake/             package config template, arm-none-eabi toolchain file
```

## Quick start (host)

```sh
cmake -S . -B build-host -G "Ninja Multi-Config"
cmake --build build-host --config Debug
ctest --test-dir build-host -C Debug
cmake --install build-host --config Debug --prefix <prefix>
```

Consume from another project:

```cmake
find_package(static-vfs 1.0 REQUIRED)
target_link_libraries(app PRIVATE static-vfs::vfs)
```

## Quick start (ARM bare-metal)

```sh
cmake -S . -B build-arm -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-none-eabi.cmake \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm        # produces lib/libvfs.a
```

Tests and examples are disabled automatically when cross-compiling. Adapt
`cmake/toolchain-arm-none-eabi.cmake` (`-mcpu=...`) to your core. On bare-metal
newlib the `<dirent.h>`/`<termios.h>` headers are unusable; the library
detects this at configure time and provides minimal `struct dirent` /
`struct termios` fallbacks, so `VFS_SUPPORT_DIR` / `VFS_SUPPORT_TERMIOS` keep
working.

## Integration

```c
#include "vfs/vfs.h"
#include "vfs/vfs_os_posix.h"        // or your RTOS hooks

int main(void)
{
    vfs_os_install_hooks(vfs_os_hooks_posix());   // 1. install OS hooks
    vfs_init();                                   // 2. init (creates mutexes)
    vfs_null_register();                          // 3. register backends
    int fd = vfs_open("/dev/null", O_WRONLY, 0);
    vfs_write(fd, "x", 1);
    vfs_close(fd);
}
```

Both registration flavors of the original are supported, so existing IDF
backend styles port over directly:

| ESP-IDF | static-vfs | notes |
|---|---|---|
| `esp_vfs_register(base_path, &esp_vfs_t, ctx)` | `vfs_register(...)` | flat `vfs_ops_t`; the library **minifies + deep-copies** the ops into static pools (uart / filesystem driver style); the caller's struct may be freed afterwards |
| `esp_vfs_register_with_id` | `vfs_register_with_id` | FD-only backends (sockets) |
| `esp_vfs_register_fd_range` | `vfs_register_fd_range` | lwip-style socket stacks |
| `esp_vfs_register_fs(base_path, &esp_vfs_fs_ops_t, flags, ctx)` | `vfs_register_fs(...)` | modular form; `VFS_FLAG_STATIC` = reference a `static const` ops (zero copy), otherwise deep-copy |
| `esp_vfs_select / esp_vfs_select_triggered(_isr)` | `vfs_select / vfs_select_triggered(_isr)` | ISR variant takes `bool *woken` |
| `open/close/read/write/...` (syscall face) | `vfs_open / vfs_close / vfs_read / vfs_write / ...` | no `_reent`; optionally retargeted onto the libc names, see [Libc syscall retarget](#libc-syscall-retarget) |
| `opendir/readdir/...` | `vfs_opendir -> vfs_dir_t*`, `vfs_readdir(vfs_dir_t*)` | replaces newlib `DIR*` with `dd_vfs_idx` (Espressif libc extension); driver `opendir` now returns an opaque `void*` handle |
| `eventfd()` | `vfs_eventfd()` | renamed to avoid clashing with host libc |
| `esp_vfs_semihost_register` | `vfs_semihost_register` | ARM/RISC-V/Xtensa semihosting conventions preserved (`bkpt 0xAB`, `ebreak`, `break 1,14`) |
| `esp_vfs_null_register` (auto-init) | `vfs_null_register()` | explicit call; `ESP_SYSTEM_INIT_FN` removed |

Naming: `esp_*` → `vfs_*`, `ESP_*` → `VFS_*`, `esp_err_t` → `vfs_err_t`,
`CONFIG_VFS_*` → CMake options baked into the generated `vfs_config.h`.

## Libc syscall retarget

ESP-IDF's `vfs_calls.c` maps libc syscall names (`_open_r`, `select`,
`opendir`, ...) onto its VFS. static-vfs ports that layer as an option:

```sh
cmake -S . -B build-arm -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-arm-none-eabi.cmake \
    -DVFS_SYSCALL_RETARGET=ON \
    -DCMAKE_BUILD_TYPE=Release
```

With the option on, `src/vfs_calls.c` defines:

- **newlib `_xxx_r` family** (`_open_r`, `_write_r`, `_lseek_r`, `_stat_r`,
  ...) — thin forwarders that ignore their `struct _reent*` argument; the
  errno set through plain `errno` lands in `__getreent()->_errno`, so
  newlib's stdio (`printf`, `fopen`) routes into the VFS automatically.
  Compiled when the toolchain provides `<sys/reent.h>` and `__NEWLIB__`.
- **POSIX plain names** (`open`, `close`, `read`, `write`, `lseek`,
  `fstat`, `fcntl`, `ioctl`, `fsync`, `pread`, `pwrite`, `select`, `stat`,
  `link`, `unlink`, `rename`, `truncate`, `ftruncate`, `access`, `utime`,
  `mkdir`, `rmdir`, the `opendir/readdir/...` family and the `tc*` termios
  family) — for picolibc and other non-newlib libcs.

Notes and caveats:

- `VFS_SYSCALL_ALIAS=ON` switches the signature-compatible names from
  forwarder functions to `__attribute__((alias("vfs_xxx")))` (the exact
  mechanism ESP-IDF uses; declarations live in `src/vfs_calls_alias.inc`,
  included from `src/vfs.c` because GCC/Clang require alias targets in the
  same translation unit). GCC/Clang only; the build falls back to forwarders
  elsewhere. `open`/`fcntl`/`ioctl` (variadic) and the `_xxx_r` family stay
  forwarders in both modes.
- The CMake package links with `-u vfs_include_syscalls_impl` so the
  retarget object survives `--gc-sections` even before any symbol references
  it (the same trick ESP-IDF uses).
- On Windows hosts the layer skips the names mingw-w64/msvcrt declares
  incompatibly (`read`, `write`, `stat`, `utime`, `mkdir`) and `select`
  (ws2_32); the option is intended for embedded targets, and defaults to
  OFF everywhere.
- Heap and process syscalls (`_sbrk`, `_exit`, `_getpid`, `_kill`,
  `environ`, ...) remain the application's responsibility.
- While the option is on, do not also provide your own `_xxx_r` definitions
  (duplicate symbols); keep the option off and write your own `syscalls.c`
  against the `vfs_*` face instead.
- The host test suite builds an explicitly configured copy of the layer
  (`tests/` generates a variant `vfs_config.h` with the option forced on)
  because a static library's behavior is fixed at build time; see
  `tests/CMakeLists.txt`.

## os-hook contract

Every OS interaction is a function pointer in `vfs_os_hook_t`
(`include/vfs/vfs_os_hook.h`). All hooks are optional unless documented:

- `mutex_*` — required in multi-threaded environments (if NULL, the library
  runs lock-free single-threaded).
- `sem_*` — required for `vfs_select()` without a socket driver; the local
  select semaphore is created/destroyed per call.
- `irq_lock/irq_unlock` — required for eventfds created with
  `EFD_SUPPORT_ISR`.
- `in_isr` / `yield_from_isr` — route eventfd writes from ISRs.
- `debugger_attached` — gates semihosting calls.
- `log` — optional diagnostics (`VFS_LOGE/W/I/D/V` macros; NULL = silent).

Reference implementations (static pools internally, no malloc either):

- **POSIX** (`os/posix`) — pthread mutex + mutex/condvar binary semaphore;
  runs on Linux, macOS, Windows/MinGW-w64 (winpthreads). Used by the tests.
- **FreeRTOS** (`os/freertos`) — `xSemaphoreCreateMutexStatic/BinaryStatic`
  pools, `portMUX` critical section, `xPortCanYield()` for `in_isr` (adapt
  per port, e.g. `__get_IPSR()` on Cortex-M). Compiled against your kernel
  headers via `VFS_OS_FREERTOS_INCLUDE_DIR`, or type-checked against stubs.
- **ThreadX** (`os/threadx`) — `TX_MUTEX`/`TX_SEMAPHORE` pools,
  `tx_interrupt_control`, `tx_thread_identify()` for ISR detection.

Call order: `vfs_os_install_hooks()` **before** `vfs_init()`; then register
backends. Calling other APIs before `vfs_init()` returns
`VFS_ERR_INVALID_STATE`.

## Compile-time configuration (CMake cache variables)

| Variable | Default | Meaning |
|---|---|---|
| `VFS_MAX_COUNT` | 8 | max registered filesystems; size of every ops pool |
| `VFS_PATH_MAX` | 15 | max path prefix length |
| `VFS_SUPPORT_IO/DIR/SELECT/TERMIOS` | ON (termios OFF on MinGW) | feature switches, Kconfig-compatible |
| `VFS_SYSCALL_RETARGET` | OFF | define libc syscall names (newlib `_xxx_r` + POSIX plain names) on top of the `vfs_*` face (`src/vfs_calls.c`) |
| `VFS_SYSCALL_ALIAS` | OFF | retarget via `__attribute__((alias))` instead of forwarder functions (GCC/Clang only) |
| `VFS_SELECT_MAX_CONCURRENT` | 1 | concurrent `vfs_select()` calls supported by the static pool (exhausted → `EAGAIN`) |
| `VFS_DIR_MAX` | 8 | open directory streams |
| `VFS_EVENTFD_MAX_FDS` | 5 | eventfds (`config->max_fds` is clamped to this) |
| `VFS_EVENTFD_SELECT_ARGS_MAX` | 64 | pending eventfd select registrations |
| `VFS_SEMIHOSTFS_MAX_MOUNT_POINTS` / `_MAX_DIRS` | 1 / 4 | semihosting capacity |

The values are written to the generated `vfs_config.h` which is installed
with the package, so consumers always match the built library.

## Behavioral notes (vs. ESP-IDF)

- Deep-copy registrations draw from pools sized `VFS_MAX_COUNT` — exactly one
  slot per registration — so pools cannot exhaust before the entry table.
- `vfs_select()` uses a pooled context (`VFS_SELECT_MAX_CONCURRENT`);
  exceeding it fails with `errno == EAGAIN` instead of succeeding like the
  heap-based original.
- The socket-select semaphore contract changed: `get_socket_select_semaphore`
  returns the semaphore **handle** (not a pointer to the driver's handle
  variable as in IDF); `vfs_select` clears it with a 0-timeout take on exit.
- `nullfs` close now actually frees the fd slot (the IDF original ORed in
  `VFS_NULL_CLOSED == 0`, leaking slots silently).
- Newlib syscall aliases are optional: enable `VFS_SYSCALL_RETARGET` (see
  [Libc syscall retarget](#libc-syscall-retarget)) or keep it off and wire
  `vfs_open`/`vfs_read`/... into your libc's syscall table yourself.
- `errno` is the plain C library errno; there is no reent indirection.

## No-dynamic-memory guarantee

`src/` and `os/` contain no `malloc/calloc/realloc` calls — verified by grep
audit. Capacities live in `vfs_config.h`; overflows return
`VFS_ERR_NO_MEM`/`ENOMEM`/`EAGAIN` rather than growing. The core allocates
its two mutexes (via hooks) during `vfs_init()`; after that, steady-state
operation touches only static storage.
