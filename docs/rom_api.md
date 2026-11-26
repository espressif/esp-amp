# HP Subcore ROM API Boundaries

ESP32-P4's HP subcore uses private libc and compiler-runtime implementations while retaining selected hardware ROM calls. Sharing ROM instructions does not imply that a function's mutable state, callbacks or peripheral accesses are safe to share. This document describes the framework's dependencies and their ownership requirements; it does not approve every ROM API available to application code.

## Runtime and Linker Policy

The subcore links toolchain implementations of libc, math and compiler helpers rather than the ROM newlib/libc, libgcc or rvfp export scripts. Syscall stubs, allocator state and Newlib reentrancy state or Picolibc TLS belong to the subcore. Normal libc calls must not reach the maincore ELF through a ROM syscall table. See [Bare-metal Runtime Interfaces](system.md#bare-metal-runtime-interfaces) for supported operations and execution contexts.

The remaining ROM-related linker inputs are:

| Linker input | Purpose |
| --- | --- |
| `esp_rom/esp32p4/ld/esp32p4.rom.ld`, or revision-selected `.rom.eco0_4.ld` / `.rom.eco5.ld` | Defines ROM entry addresses for the selected silicon revision; naming depends on the SDK |
| `esp_rom/esp32p4/ld/esp32p4.rom.api.ld` | Provides public `esp_rom_*` aliases |
| `riscv/ld/rom.api.ld` | Provides compatibility aliases for interrupt APIs |
| IDF 6 HAL `esp_hal_wdt/esp32p4/rom.wdt.ld` and `esp_hal_systimer/esp32p4/rom.systimer.ld` | Can be added by transitive HAL dependencies; exported addresses do not imply that the subcore calls those functions |

These paths are relative to ESP-IDF's `components` directory. AMP selects the P4 base script in its [ROM component stub](../components/esp_amp/idf_stub/esp_rom/CMakeLists.txt). Peripheral linker symbols and AMP's generated memory/section scripts do not supply ROM libc implementations.

The base and API scripts export more functions than the framework calls. An unused absolute ROM symbol does not copy the function into subcore RAM. Conversely, a symbol being available does not make it safe to call. This policy is enforced by the framework's link configuration, not by hardware access restrictions or a complete symbol allowlist.

## Retained Hardware Calls

AMP retains the following ROM calls for interrupt setup and startup. When debugging ROM code, use symbols for the matching silicon revision and ROM build.

| ROM entry | State and sharing requirements |
| --- | --- |
| `esp_rom_route_intr_matrix` | Selects the interrupt-routing bank using its core-id argument. AMP supplies CPU1's id. Callers must own the target route and use valid parameters; conflicting writes to the same route can race. |
| `esprv_int_set_priority` | Updates the executing core's self-CLIC priority register without a libc callback. Valid priority/interrupt parameters and ownership of that core's interrupt configuration are required. |
| `esprv_int_enable` | Updates the executing core's self-CLIC enable registers without a libc callback. It does not grant ownership of another core's interrupt configuration. |
| `ets_set_appcpu_boot_addr` | Writes a shared CPU1 launch register. Maincore publishes the entry and subcore acknowledges it by clearing the register. This handshake requires coordinated startup; it does not make overlapping stop/reload/start operations safe. |

Other profiles can retain additional helpers, such as `esprv_int_disable`. Application-added ROM calls require their own analysis of mutable state, indirect callbacks, error paths and register ownership. The table lists framework dependencies.

Maincore owns console initialization and ROM print hooks. HP-subcore startup does not reinstall those hooks or change the shared ROM console selector. Early, unrouted and panic output uses AMP's direct UART/USB FIFO backend, bypassing ROM printf/output callbacks. Direct FIFO access can still interleave with maincore output; use the [routed print workflow](system.md#subcore-print-workflow) for normal subcore messages.

## HP Timing and Clock Changes

HP-subcore `esp_amp_platform_get_time_ms` and busy delays read SYSTIMER counter 0, initialized by maincore for `esp_timer`. P4's fixed XTAL-derived counter runs at 16 ticks/us independently of CPU frequency. Delay comparisons use raw ticks; milliseconds are converted with 64-bit arithmetic. The subcore does not use ROM ticks/us calibration or change the counter, clock, stall configuration or alarms.

Snapshot capture uses shared latch registers. Reads follow IDF's low/high/low retry protocol to handle another core or ISR refreshing the latch. Maincore must keep the timer initialized while the subcore uses these APIs. This provides a stable timebase across CPU frequency changes; it is not a claim that arbitrary HP sleep, peripheral shutdown or concurrent timer reconfiguration is supported. LP timing remains cycle-based.

The subcore interrupt entry omits the maincore's RTOS-only PM/trace hooks. Enabling maincore PM does not give the bare-metal subcore a FreeRTOS scheduler or per-core PM state.

## Subcore Runtime Initialization

After ROM transfers control to AMP, [the P4 entry code](../components/esp_amp/idf_stub/esp_system/port/soc/esp32p4/start.S) performs the following sequence:

1. Initialize `gp`, then clear BSS using subcore-local `memset`. This call uses the inherited early stack before switching `sp`.
2. Switch `sp` to `__stack_top`. Set up Picolibc TLS, or register Newlib's local finalization through local `atexit`, then run local `__libc_init_array` and constructors.
3. Enter [subcore startup](../components/esp_amp/idf_stub/esp_system/port/soc/esp32p4/startup.c), configure CPU-local vectors and interrupt routing, acknowledge the launch address and enable the FPU as configured before calling `main`. Launch acknowledgement uses the ROM launch-register helper. Software-interrupt installation uses the ROM routing and CLIC APIs listed above.
4. If HP-subcore `main` returns, execute subcore-local `exit` and finalization.

User constructors and destructors can introduce additional dependencies and must obey the same supported runtime and ROM API contracts. Private runtime state does not establish arbitrary ISR reentrancy or concurrent-call safety.
