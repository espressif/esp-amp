/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "esp_amp.h"

#if !CONFIG_LIBC_PICOLIBC
#include <reent.h>
#endif

#include "libc_test_common.h"

#define ASSERT_UNSUPPORTED(call) do { \
    errno = 0; \
    assert((call) == -1); \
    assert(errno == ENOSYS); \
} while (0)

void test_syscalls(void)
{
    char buffer = 'x';
    struct stat st;
    ASSERT_UNSUPPORTED(read(STDIN_FILENO, &buffer, 1));
    assert(buffer == 'x');
    ASSERT_UNSUPPORTED(write(STDOUT_FILENO, &buffer, 1));
    ASSERT_UNSUPPORTED(fstat(STDOUT_FILENO, &st));
    ASSERT_UNSUPPORTED(lseek(STDIN_FILENO, 0, SEEK_SET));
    ASSERT_UNSUPPORTED(close(STDIN_FILENO));
    ASSERT_UNSUPPORTED(kill(1, SIGTERM));

    errno = EACCES;
    assert(getpid() == 1);
    assert(errno == EACCES);

#if !CONFIG_LIBC_PICOLIBC
    /* Explicit reentrant calls must not overwrite the ordinary caller's errno. */
    struct _reent caller = {0};
    assert(_read_r(&caller, STDIN_FILENO, &buffer, 1) == -1);
    assert(caller._errno == ENOSYS);
    assert(errno == EACCES);

    caller._errno = 0;
    assert(_write_r(&caller, STDOUT_FILENO, &buffer, 1) == -1);
    assert(caller._errno == ENOSYS);
    assert(errno == EACCES);
#endif
}
