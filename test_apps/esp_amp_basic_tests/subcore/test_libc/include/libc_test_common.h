/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdint.h>
#include <stdatomic.h>

#define LIBC_SYS_INFO_ID 0
#define LIBC_READY (1 << 0)
#define LIBC_COMPLETE (1 << 1)

enum {
    LIBC_CORE = 1,
    LIBC_HEAP,
    LIBC_FORMAT,
    LIBC_SYSCALLS,
    LIBC_TIME,
    INIT_FINI_FINI,
    INIT_FINI_EXIT,
    INIT_FINI_RETURN,
};

enum {
    INIT_FINI_CONSTRUCTOR = 1 << 0,
    INIT_FINI_LOCAL_DESTRUCTOR = 1 << 1,
    INIT_FINI_TERMINAL_EXIT = 1 << 2,
};

typedef struct {
    atomic_uint phase;
    atomic_uint ready;
    atomic_uint done;
    atomic_uint backwards;
    uint64_t before;
    uint64_t after;
} libc_time_state_t;

typedef struct {
    uint32_t mode;
    atomic_uint core_bits;
    atomic_uint flags;
    atomic_uint callback_order;
    atomic_uint global_destructors;
    atomic_uint fini_calls;
    atomic_uint exit_status;
    libc_time_state_t time;
} libc_test_state_t;

#define LIBC_MATH (1 << 0)
#define LIBC_CPP_INIT (1 << 1)
#define LIBC_MEMORY (1 << 2)
#define LIBC_STRING (1 << 3)
#define LIBC_FLOAT_ISR (1 << 4)
#define LIBC_CORE_ALL (LIBC_MATH | LIBC_CPP_INIT | LIBC_MEMORY | LIBC_STRING | LIBC_FLOAT_ISR)

#ifdef __cplusplus
extern "C" {
#endif
void test_core(libc_test_state_t *state);
void test_heap(void);
void test_allocations(void);
void test_buffer_format(void);
void test_syscalls(void);
void test_time(libc_time_state_t *state);
int test_init_fini(libc_test_state_t *state);
#ifdef __cplusplus
}
#endif
