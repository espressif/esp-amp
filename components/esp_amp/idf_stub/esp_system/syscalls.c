/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
*
* SPDX-License-Identifier: Apache-2.0
*/

#include "sdkconfig.h"
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* Prebuilt libc can introduce syscall references after LTO symbol resolution.
 * Emit the ABI entry points as external definitions; linker GC can still drop
 * functions that are not needed by the final image.
 */
#if CONFIG_ESP_AMP_SUBCORE_LTO_ENABLE
#define ESP_AMP_SYSCALL_ATTR __attribute__((used, externally_visible))
#else
#define ESP_AMP_SYSCALL_ATTR
#endif

#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
extern char _end;
extern char __heap_end;
static char *heap_ptr = &_end;
#endif

#if !CONFIG_LIBC_PICOLIBC
#include <reent.h>

/* NON_OS_BUILD omits crtbegin.o and IDF's cxx_guards.cpp. Match IDF's
 * single-image DSO handle so C++ global destructors can register with libc.
 * Picolibc provides its own handle; unreferenced Newlib storage is discarded.
 */
void *__dso_handle __attribute__((weak, visibility("hidden"))) = NULL;

ESP_AMP_SYSCALL_ATTR struct _reent *__getreent(void)
{
    return _GLOBAL_REENT;
}

ESP_AMP_SYSCALL_ATTR int _fstat_r(struct _reent *r, int fd, struct stat *st)
{
    __errno_r(r) = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR int _close_r(struct _reent *r, int fd)
{
    __errno_r(r) = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR off_t _lseek_r(struct _reent *r, int fd, off_t offset, int whence)
{
    __errno_r(r) = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR ssize_t _read_r(struct _reent *r, int fd, void *buffer, size_t size)
{
    __errno_r(r) = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR ssize_t _write_r(struct _reent *r, int fd, const void *buffer, size_t size)
{
    __errno_r(r) = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR int _getpid_r(struct _reent *r)
{
    return 1;
}

ESP_AMP_SYSCALL_ATTR int _kill_r(struct _reent *r, int pid, int sig)
{
    __errno_r(r) = ENOSYS;
    return -1;
}
#else
ESP_AMP_SYSCALL_ATTR int fstat(int fd, struct stat *st)
{
    errno = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR int close(int fd)
{
    errno = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR off_t lseek(int fd, off_t offset, int whence)
{
    errno = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR ssize_t read(int fd, void *buffer, size_t size)
{
    errno = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR ssize_t write(int fd, const void *buffer, size_t size)
{
    errno = ENOSYS;
    return -1;
}

ESP_AMP_SYSCALL_ATTR int getpid(void)
{
    return 1;
}

ESP_AMP_SYSCALL_ATTR int kill(int pid, int sig)
{
    errno = ENOSYS;
    return -1;
}
#endif

ESP_AMP_SYSCALL_ATTR void *_sbrk(ptrdiff_t increment)
{
#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
    uintptr_t current = (uintptr_t)heap_ptr;
    uintptr_t start = (uintptr_t)&_end;
    uintptr_t limit = (uintptr_t)&__heap_end;

    if (increment >= 0) {
        if ((uintptr_t)increment > limit - current) {
            goto no_memory;
        }
        heap_ptr = (char *)(current + (uintptr_t)increment);
    } else {
        /* Avoid negating PTRDIFF_MIN or doing out-of-bounds pointer arithmetic. */
        uintptr_t decrease = (uintptr_t)(-(increment + 1)) + 1;
        if (decrease > current - start) {
            goto no_memory;
        }
        heap_ptr = (char *)(current - decrease);
    }
    return (void *)current;

no_memory:
#endif
    errno = ENOMEM;
    return (void *) -1;
}

#if CONFIG_LIBC_PICOLIBC
/* Picolibc malloc calls sbrk, rather than newlib's _sbrk entry point. */
ESP_AMP_SYSCALL_ATTR void *sbrk(ptrdiff_t increment) __attribute__((alias("_sbrk")));
#endif

void esp_amp_include_syscalls_impl(void)
{
}
