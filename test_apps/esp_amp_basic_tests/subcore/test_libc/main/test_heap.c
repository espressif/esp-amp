/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>
#include <stdlib.h>

#include "esp_amp.h"

#if CONFIG_LIBC_PICOLIBC
#define heap_break sbrk
#else
extern void *_sbrk(ptrdiff_t increment);
#define heap_break _sbrk
#endif
#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
extern char _end;
extern char __heap_end;
#endif

#include "libc_test_common.h"

static void assert_heap_failure(ptrdiff_t increment)
{
#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
    void *before = heap_break(0);
#endif
    errno = 0;
    assert(heap_break(increment) == (void *) -1);
    assert(errno == ENOMEM);
#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
    assert(heap_break(0) == before);
    assert(errno == ENOMEM);
#endif
}

void test_heap(void)
{
    /* Exclusive backend access: do not allocate or write heap data in this test. */
#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
    errno = EACCES;
    uintptr_t initial = (uintptr_t)heap_break(0);
    assert(initial != UINTPTR_MAX);
    assert(errno == EACCES);
    assert_heap_failure(-(PTRDIFF_MAX / 2));
    assert_heap_failure(PTRDIFF_MIN);
    assert_heap_failure(PTRDIFF_MAX);

    errno = EACCES;
    assert((uintptr_t)heap_break(64) == initial);
    assert((uintptr_t)heap_break(0) == initial + 64);
    assert((uintptr_t)heap_break(-64) == initial + 64);
    assert((uintptr_t)heap_break(0) == initial);
    assert(errno == EACCES);

    /* Find both exact boundaries without assuming startup has not used malloc. */
    size_t below = 0;
    while (heap_break(-1) != (void *) -1) {
        assert(++below <= CONFIG_ESP_AMP_SUBCORE_HEAP_SIZE + 8);
    }
    assert(errno == ENOMEM);
    assert_heap_failure(-1);
    assert(heap_break(0) == &_end);
    size_t capacity = 0;
    while (heap_break(1) != (void *) -1) {
        assert(++capacity <= CONFIG_ESP_AMP_SUBCORE_HEAP_SIZE + 8);
    }
    assert(capacity >= CONFIG_ESP_AMP_SUBCORE_HEAP_SIZE);
    assert(errno == ENOMEM);
    assert_heap_failure(1);
    assert(heap_break(0) == &__heap_end);

    /* Restore the original allocator break before AMP or libc can allocate. */
    errno = EACCES;
    assert(heap_break(-(ptrdiff_t)(capacity - below)) != (void *) -1);
    assert((uintptr_t)heap_break(0) == initial);
    assert(errno == EACCES);
#else
    assert_heap_failure(0);
    assert_heap_failure(1);
    assert_heap_failure(-1);
    assert_heap_failure(PTRDIFF_MAX);
    assert_heap_failure(PTRDIFF_MIN);
#endif

}

#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
void test_basic_allocation()
{
    for (int i = 1; i <= 10; i++) {
        /* Vary allocation sizes while a second, odd-sized block stays live.
         * Check that writes and free/reallocation preserve the other block.
         */
        size_t size = i * 16 * sizeof(int);
        uint8_t *ptr = (uint8_t *)malloc(size);
        assert(ptr != NULL);
        uint8_t *other = (uint8_t *)malloc(37);
        assert(other != NULL);
        for (size_t j = 0; j < size; j++) {
            ptr[j] = (uint8_t)(j ^ i);
        }
        for (size_t j = 0; j < 37; j++) {
            other[j] = (uint8_t)(j ^ 0xa5);
        }
        for (size_t j = 0; j < size; j++) {
            assert(ptr[j] == (uint8_t)(j ^ i));
        }
        free(ptr);

        ptr = (uint8_t *)malloc(size);
        assert(ptr != NULL);
        for (size_t j = 0; j < 37; j++) {
            assert(other[j] == (uint8_t)(j ^ 0xa5));
        }
        free(ptr);
        free(other);
    }
}

void test_zero_allocation()
{
    void *ptr = malloc(0);
    free(ptr);

    ptr = calloc(0, 10);
    free(ptr);
}

void test_large_allocation()
{
    void *ptr = malloc(INT32_MAX / 2);
    assert(ptr == NULL);
    free(ptr);
}

void test_realloc()
{
    uint8_t *ptr = (uint8_t *)malloc(100);
    assert(ptr != NULL);
    for (size_t i = 0; i < 100; i++) {
        ptr[i] = (uint8_t)i;
    }

    // Shrink memory
    uint8_t *new_ptr = (uint8_t *)realloc(ptr, 50);
    assert(new_ptr != NULL);
    for (size_t i = 0; i < 50; i++) {
        assert(new_ptr[i] == (uint8_t)i);
    }

    // Expand memory
    new_ptr = (uint8_t *)realloc(new_ptr, 200);
    assert(new_ptr != NULL);
    for (size_t i = 0; i < 50; i++) {
        assert(new_ptr[i] == (uint8_t)i);
    }
    for (size_t i = 50; i < 200; i++) {
        new_ptr[i] = (uint8_t)i;
    }

    // Failed growth must preserve the original allocation and its contents.
    void *failed = realloc(new_ptr, INT32_MAX / 2);
    assert(failed == NULL);
    for (size_t i = 0; i < 200; i++) {
        assert(new_ptr[i] == (uint8_t)i);
    }

    // Free memory
    free(new_ptr);
}

void test_calloc_initialization()
{
    size_t num_elements = 10;
    size_t element_size = sizeof(int);

    int *arr = (int *)calloc(num_elements, element_size);
    assert(arr != NULL);

    for (size_t i = 0; i < num_elements; i++) {
        assert(arr[i] == 0);
    }

    free(arr);
}
#endif /* CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP */

void test_allocations(void)
{
#if CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP
    test_basic_allocation();
    test_zero_allocation();
    test_large_allocation();
    test_realloc();
    test_calloc_initialization();
#else
    void *ptr = malloc(100);
    assert(ptr == NULL);
#endif
}
