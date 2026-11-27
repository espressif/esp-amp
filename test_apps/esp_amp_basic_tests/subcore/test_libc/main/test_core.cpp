/*
 * SPDX-FileCopyrightText: 2024-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <cmath>
#include <stdlib.h>
#include <string.h>

#include "esp_amp.h"

#include "libc_test_common.h"

#define SW_INTR_ID_ISR_FLOAT SW_INTR_ID_0

atomic_uint *test_bits = NULL;
/* Observe startup execution independently of the constructor's initialized value. */
static volatile unsigned constructor_calls;

// Minimal constructor smoke test; destructor/exit ordering is covered by test_init_fini.
class GlobalObject {
public:
    GlobalObject() : value(0x51a7c0de)
    {
        constructor_calls = constructor_calls + 1;
    }

    uint32_t value;
};

// Instantiate the global object
GlobalObject global_instance;

bool areAlmostEqual(double a, double b)
{
    return fabs(a - b) < 1e-6;
}

void test_math()
{
    volatile float input_a = 3.0 * M_PI / 2.0;
    volatile float input_b = 0.0;
    volatile float input_c = 1.0;
    volatile float input_d = 2.0;
    volatile float input_e = 4.0;
    volatile float input_f = 1.5;

    assert(areAlmostEqual(sin(input_a), -1));       // sin(3pi/2) = -1
    assert(areAlmostEqual(cos(input_a), 0));        // cos(3pi/2) = 0
    assert(areAlmostEqual(tan(input_a / 2.0), -1)); // tan(3pi/4) = -1

    assert(log(input_c) == 0);                      // log(1) = 0
    assert(log10(input_c) == 0);                    // log10(1) = 0
    assert(exp(input_b) == 1);                      // exp(0) = 1
    assert(sqrt(input_e) == 2);                     // sqrt(4) = 2
    assert(pow(input_d, 3) == 8);                   // 2^3 = 8

    assert(areAlmostEqual(fabs(-input_f), 1.5));    // abs(-1.5) = 1.5
    assert(ceil(input_f) == 2);                     // ceil(1.5) = 2
    assert(floor(input_f) == 1);                    // floor(1.5) = 1
    assert(round(input_f) == 2);                    // round(1.5) = 2
    assert(areAlmostEqual(fmod(input_f, 3), 1.5));  // fmod(1.5, 3) = 1.5

    atomic_fetch_or(test_bits, LIBC_MATH);
}

void test_string()
{
    // Test strcmp
    assert(strcmp("hello", "hello") == 0);
    assert(strcmp("hello", "world") < 0);
    assert(strcmp("world", "hello") > 0);

    // Test strlen
    assert(strlen("test") == 4);

    // Test strcpy
    char buffer[20];
    strcpy(buffer, "test");
    assert(strcmp(buffer, "test") == 0);

    atomic_fetch_or(test_bits, LIBC_STRING);
}

void test_memory()
{

    // Test memset
    char buffer[10];
    memset(buffer, 'A', sizeof(buffer));
    for (int i = 0; i < 10; i++) {
        assert(buffer[i] == 'A');
    }

    // Test memcpy
    char src[] = "Hello, World!";
    char dest[20];
    memcpy(dest, src, strlen(src) + 1);
    assert(strcmp(dest, src) == 0);

    // Test memmove
    char src2[] = "Hello, World!";
    char dest2[20];
    memmove(dest2, src2, strlen(src2) + 1);
    assert(strcmp(dest2, src2) == 0);

    // Exercise both overlapping directions, including the string terminator.
    void *(*volatile move)(void *, const void *, size_t) = memmove;
    char overlap[16] = "0123456789";
    move(overlap + 2, overlap, 11);
    assert(strcmp(overlap, "010123456789") == 0);
    move(overlap, overlap + 2, 11);
    assert(strcmp(overlap, "0123456789") == 0);

    // Test memcmp
    char str1[] = "Hello";
    char str2[] = "World";
    assert(memcmp(str1, str2, 5) < 0);
    assert(memcmp(str2, str1, 5) > 0);
    assert(memcmp(str1, str1, 5) == 0);

    atomic_fetch_or(test_bits, LIBC_MEMORY);
}

int test_float_in_isr(void *args)
{
    printf("ISR float test\r\n");
    volatile float a = 3.14159;
    volatile float b = 2.71828;
    float c = a + b;
    printf("ISR float test result: %f\r\n", c);
    atomic_fetch_or(test_bits, LIBC_FLOAT_ISR);
    return 0;
}

extern "C" void test_core(libc_test_state_t *state)
{
    test_bits = &state->core_bits;

    esp_amp_sw_intr_add_handler(SW_INTR_ID_ISR_FLOAT, test_float_in_isr, NULL, NULL);

    esp_amp_event_notify(LIBC_READY);

    test_math();
    test_string();
    test_memory();

    assert(constructor_calls == 1);
    assert(global_instance.value == 0x51a7c0de);
    atomic_fetch_or(test_bits, LIBC_CPP_INIT);

    while (1) {
        esp_amp_platform_delay_ms(1000);
    }
}
