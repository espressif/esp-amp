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
| IDF 6 HAL `esp_hal_wdt/esp32p4/rom.wdt.ld` and `esp_hal_systimer/esp32p4/rom.systimer.ld` | Can be added by transitive HAL dependencies; exported addresses do not imply that the child calls those functions |

These paths are relative to ESP-IDF's `components` directory. AMP selects the P4 base script in its [ROM component stub](../components/esp_amp/idf_stub/esp_rom/CMakeLists.txt). Peripheral linker symbols and AMP's generated memory/section scripts do not supply ROM libc implementations.

The base and API scripts export more functions than the framework calls. An unused absolute ROM symbol does not copy the function into subcore RAM. Conversely, a symbol being available does not make it safe to call. This policy is enforced by the framework's link configuration, not by hardware access restrictions or a complete symbol allowlist.

## Retained Hardware Calls

The retained interrupt and launch entries below have been inspected in old/new ROM images, including physical revision 1.0 and 3.1 dumps. Internal addresses can differ between silicon revisions and ROM builds; use the matching ROM identity when interpreting PCs. The observed behavior is not approval of uninspected entry points or configurations.

| ROM entry | State and sharing requirements |
| --- | --- |
| `esp_rom_route_intr_matrix` | Selects the interrupt-routing bank using its core-id argument. AMP supplies CPU1's id. Callers must own the target route and use valid parameters; conflicting writes to the same route can race. |
| `esprv_int_set_priority` | Updates the executing core's self-CLIC priority register without a libc callback. Valid priority/interrupt parameters and ownership of that core's interrupt configuration are required. |
| `esprv_int_enable` | Updates the executing core's self-CLIC enable registers without a libc callback. It does not grant ownership of another core's interrupt configuration. |
| `ets_set_appcpu_boot_addr` | Writes a shared CPU1 launch register. Maincore publishes the entry and subcore acknowledges it by clearing the register. This handshake requires coordinated startup; it does not make overlapping stop/reload/start operations safe. |

Other profiles can retain additional helpers, such as `esprv_int_disable`. Application-added ROM calls require their own analysis of mutable state, indirect callbacks, error paths and register ownership; the table is an observed framework dependency set rather than an exhaustive application API list.

Maincore owns console initialization and ROM print hooks. HP-subcore startup does not reinstall those hooks or change the shared ROM console selector. Early, unrouted and panic output uses AMP's direct UART/USB FIFO backend, bypassing ROM printf/output callbacks. Direct FIFO access can still interleave with maincore output; use the [routed print workflow](system.md#subcore-print-workflow) for normal subcore messages.

## HP Timing and Clock Changes

HP-subcore `esp_amp_platform_get_time_ms` and busy delays read SYSTIMER counter 0, initialized by maincore for `esp_timer`. P4's fixed XTAL-derived counter runs at 16 ticks/us independently of CPU frequency. Delay comparisons use raw ticks; milliseconds are converted with 64-bit arithmetic. The child does not use ROM ticks/us calibration or change the counter, clock, stall configuration or alarms.

Snapshot capture uses shared latch registers. Reads follow IDF's low/high/low retry protocol to handle another core or ISR refreshing the latch. Maincore must keep the timer initialized while the child uses these APIs. This provides a stable timebase across CPU frequency changes; it is not a claim that arbitrary HP sleep, peripheral shutdown or concurrent timer reconfiguration is supported. LP timing remains cycle-based.

The child interrupt entry omits the parent's RTOS-only PM/trace hooks. Enabling maincore PM does not give the bare-metal child a FreeRTOS scheduler or per-core PM state.

## Subcore Runtime Initialization

After ROM transfers control to AMP, [the P4 entry code](../components/esp_amp/idf_stub/esp_system/port/soc/esp32p4/start.S) performs the following sequence:

1. Initialize `gp`, then clear BSS using child-local `memset`. This call occurs before switching `sp` and can still use the inherited early stack. The inspected implementations do not depend on ROM callbacks, TLS or the allocator; localizing `memset` does not permit reclaiming the early-stack reservation.
2. Switch `sp` to `__stack_top`. Set up Picolibc TLS, or register Newlib's local finalization through local `atexit`, then run local `__libc_init_array` and constructors.
3. Enter [subcore startup](../components/esp_amp/idf_stub/esp_system/port/soc/esp32p4/startup.c), configure CPU-local vectors and interrupt routing, acknowledge the launch address and enable the FPU as configured before calling `main`. The explicit ROM call in the inspected framework startup body is the launch-address acknowledgement; software-interrupt installation later uses the retained routing/CLIC APIs.
4. If HP-subcore `main` returns, execute child-local `exit` and finalization.

User constructors and destructors can introduce additional dependencies and must obey the same supported runtime and ROM API contracts. Private runtime state does not establish arbitrary ISR reentrancy or concurrent-call safety.

## Verification and Limits

[Libc tests](../test_apps/esp_amp_basic_tests/subcore/test_libc/main/) cover syscall failure semantics, explicit Newlib caller-errno isolation, heap bounds, buffer formatting and initialization/finalization. [The stdio test](../test_apps/esp_amp_basic_tests/maincore/test_stdio_main.c) checks that P4 child startup preserves the maincore ROM print hook and that tested child output does not invoke it.

ELF/map and disassembly inspection of the IDF 5.3/6.1 P4 test images confirms that the inspected libc/compiler-runtime symbols and early `memset`, `atexit`, initialization and exit functions resolve to child RAM, while the listed hardware calls resolve to ROM. The P4 syscall case temporarily installs persistent probes for the ROM table's `__getreent`, `_read_r` and `_abort` slots before child startup. CPU0 calls forward to the original handlers; CPU1 callbacks are counted, and the original table is restored before result assertions. Newlib also checks CPU0 forwarding explicitly. This covers the tested slots and execution paths, not the entire ROM table. Tests of return values alone do not establish that every transitive call avoids maincore state.

P4 CI builds additionally reject absolute child symbols exported by the SDK's ROM libc, Newlib, libgcc and rvfp scripts. This catches accidental runtime relinking; hardware ROM exports remain available. It does not detect every indirect call or a custom alias to a ROM address.

This evidence does not prove every ROM error path, identical hardware-function behavior on every supported revision, or safety of arbitrary application ROM calls. There is no complete isolation test suite covering all ROM exports, indirect callbacks and pre-entry ROM execution.
