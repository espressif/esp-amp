# Subcore Build Tips

This document covers build configuration and optimization techniques for ESP-AMP subcore applications, including toolchain settings, memory management, and hardware-specific considerations for resource-constrained environments.

## Common Toolchain Settings

Subcore applications use the SDK's selected libc: Newlib on IDF 5.x, and Picolibc by default on IDF 6.x. `CONFIG_ESP_AMP_SUBCORE_LIBC_FLOAT_FORMAT` defaults to integer-only buffer formatting on LP subcores and floating-point formatting on HP subcores. Newlib uses its nano library for integer-only formatting and its full library for floating-point formatting; Picolibc selects its upstream long-integer or double-precision formatter. See [Libc Buffer Formatting](./system.md#libc-buffer-formatting) for capability limits and heap requirements. The [subcore build entry](../components/esp_amp/cmake/subcore_project.cmake) selects the toolchain for the SDK version.

Additional options are defined [here](../components/esp_amp/cmake/subcore_project.cmake). Console output is wrapped by [`esp_amp_subcore_printf`](../components/esp_amp/system/esp_amp_print.c) to support LP UART, HP UART and the supplicant transport. [`esp_amp_subcore_abort()`](../components/esp_amp/system/esp_amp_panic/panic_subcore.c) wraps `abort` to capture subcore panic diagnostics.

Syscalls required by the selected libc are defined [here](../components/esp_amp/idf_stub/esp_system/syscalls.c).

## C++ Initialization and Cleanup

Global constructors run before the subcore's `main()`, and automatic C++ objects are destroyed when their scope ends. Registered `atexit` handlers and C++ global destructors run through the selected libc's `exit()` path before the toolchain's terminal `_exit()` operation. LP startup halts after `main()` returns without implicit global cleanup; P4 startup calls `exit(0)` after `main()` returns. Arrange explicit global-resource cleanup before returning from LP `main()`. Stopping the LP subcore does not unwind its C++ stack.

## IDF Stub

The build process of ESP-AMP subcore project is almost the same as maincore project. Subfolders under `$IDF_PATH/components` will be automatically registered as subcore project's components. The ones specified as subcore project's dependencies will be compiled into static libraries and eventually be linked into the ELF file. However, most IDF components assume a FreeRTOS environment and give errors when built with subcore project's baremetal environment. Therefore, we create a series of baremetal-compliant components under [idf_stub](../components/esp_amp/idf_stub) to override IDF components with the same name. For example, LP core has no access to ROM APIs, and thus we create a trimmed esp_rom component under idf_stub to prevent subcore application from linking against memory addresses that are not accessible from subcore.

## 64-bit Integer Arithmetic Library

64-bit integer arithmetic operations are normally resolved by `libgcc.a`. However, the implementation in `libgcc.a` is usually optimized for performance and results in larger code size. For example, `__udivdi3` (unsigned division for 64-bit integers) and `__umoddi3` (unsigned modulo operation for 64-bit integers) require approximately 800 bytes in code size. To reduce this code size overhead, we adopt [arith64](https://github.com/glitchub/arith64), which provides smaller implementations at the cost of performance. The comparison between libgcc and arith64 is listed below.

| operation | gcc | arith64 | diff |
| --------- | --- | ------- | ---- |
| __udivdi3 | 862 B / 420 cycle | 274 B / 1043 cycle | \- 588 B / 2.48x slower |
| __umoddi3 | 808 B / 441 cycle | 274 B / 1029 cycle | \- 534 B / 2.33x slower |

`libgcc.a` is the default choice. To use arith64 instead, set Kconfig option `CONFIG_ESP_AMP_SUBCORE_USE_ARITH64=y`.

**When to use arith64:** Choose arith64 when code size is more critical than performance, particularly in memory-constrained subcore applications where 64-bit arithmetic operations are infrequent.

### Floating-Point Support

ESP32-P4 HP core supports RISC-V Single-Precision Floating-Point extension. This enables hardware FPU acceleration for floating-point arithmetic and thus provide a significant performance boost for applications that rely heavily on floating-point operations. ESP-AMP enables this feature by default when the ESP32-P4 HP core is selected as the subcore. However, this feature comes with trade-offs, particularly in terms of context switch overhead. Hardware-based floating-point operations require saving and restoring additional registers, which can increase the time needed for context switching. This overhead can impact ISR handling speed and compromise the system's real-time performance. ESP-AMP offers the flexibility to whether enable hardware FPU in ISRs or not. By default, it is disabled to achieve better real-time performance, and any attempt to execute floating-point instructions in ISR context will result in an illegal instruction exception. If you decide to enable hardware-based floating-point operations in ISRs, set `CONFIG_ESP_AMP_SUBCORE_ENABLE_HW_FPU_IN_ISR=y`.

LP subcores implement floating-point arithmetic in software using the toolchain runtime. This increases code size and execution cost; prefer integer arithmetic on LP targets. Arithmetic support is separate from the libc buffer-formatting option described above.

**NOTE**: Printing floating-point numbers to the console is not supported by either HP or LP subcore.

### Heap & Stack

Dynamic memory allocation is disabled by default. Enable it with `CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP=y` and configure the heap size with `CONFIG_ESP_AMP_SUBCORE_HEAP_SIZE`. With heap support disabled, nonzero `malloc()` requests fail with `NULL` and `ENOMEM`.

Stack is allocated from RTC RAM on ESP32-C5 and ESP32-C6 and from HP RAM on ESP32-P4. At present, stack smashing detection & protection mechanism is not supported on subcore. As stack grows, it may overwrite heap or `.bss` section without any warning and cause unpredictable results. Therefore, it is recommended to reserve enough stack space for subcore application. Sdkconfig option `ESP_AMP_SUBCORE_STACK_SIZE_MIN` can be used to specify the minimum stack size. If the remaining memory space is insufficient to allocate the stack, build will fail.

### Go Beyond Limited RTCRAM

By default, subcore firmware is loaded into RTC RAM if subcore type is LP core. However, the limited size of RTC RAM (16KB on ESP32-C5 and ESP32-C6) can go short soon as LP core firmware grows. ESP-AMP allows you to load subcore firmware into HP RAM by setting Kconfig option `CONFIG_ESP_AMP_SUBCORE_USE_HP_MEM=y`. Please refer to [Memory Layout Doc](./memory_layout.md) for more details.

## Assertion

Similar to maincore project, subcore project also supports three different assertion levels via Kconfig options. Choose the appropriate level based on your debugging needs and code size constraints:

- `CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE`: Most verbose. Assertion content and line number will be printed on failure. The abundant assertion information is helpful for debugging, but significantly increases code size. **Use during development.**
- `CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT`: Enable silent assertions. Less verbose. Failed assertions will only print aborting address, and user needs to find line number manually. On the other hand, it introduces minimal overhead. **Recommended for production builds where some safety is needed.**
- `CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_DISABLE`: Assertions are disabled. There won't be an abort even when fatal errors happen. Device may run into undefined behavior. **Use only when code size is extremely critical and you're confident in code correctness.**

## Link Time Optimization (LTO)

Link Time Optimization (LTO) can further reduce binary size by enabling more aggressive optimizations across the entire program. When enabled, LTO generates an intermediate representation that allows the linker to treat multiple object files as a single compilation unit, enabling cross-module optimizations that are not possible during normal compilation.

However, LTO can interfere with ESP-IDF's linker script generation system (ldgen). During LTO, symbol names that guide ldgen's section placement decisions may be modified or eliminated, causing ldgen to place objects and sections in incorrect memory destinations. 

In ESP-AMP, LTO can be safely enabled only when `CONFIG_ESP_AMP_SUBCORE_BUILD_TYPE_PURE_RTC_RAM_APP=y` is configured. In this build type, all sections are placed in RTC RAM, providing only one possible destination. This ensures ldgen to produce correct results even with LTO enabled.

The virtqueue, RPMsg and both RPC examples provide `sdkconfig.pure_rtc_lto`. From one of those example directories, build for ESP32-C6 with a fresh sdkconfig so the profile's defaults take effect.

```sh
idf.py -B build-pure-rtc-lto -D IDF_TARGET=esp32c6 \
    -D SDKCONFIG=build-pure-rtc-lto/sdkconfig \
    -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.pure_rtc_lto' build
```

**Note:** The standard `idf.py size` command does not work correctly with LTO-enabled builds. Use the next-generation size analysis tool instead:

```shell
python3 -m esp_idf_size.ng --lto [--archives] [--files] [--diff another_map_file] map_file
```
