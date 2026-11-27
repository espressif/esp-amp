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

## Early Startup

CPU1 executes a ROM reset prefix before entering AMP's `_start`. On first release, AMP sets bit 31 in the launch register to select CPU1's early ROM dispatch. ROM clears the marker before jumping to the SRAM address. This marker is separate from the SRAM uncached-alias address.

Early dispatch skips the ROM routine that would reinitialize the shared stack guard and toggle RNG sampling after CPU0 has initialized them.

For P4 HP builds, `ESP_SYSTEM_INIT_FN(esp_amp_prepare_cpu1, CORE, BIT(0), 99)` runs on CPU0 in stage `CORE` (stage number 0), priority 99. It follows the early eFuse/application-information hooks (priorities 1, 10, 20 and 21), and precedes `init_heap` (100), `esp_timer_init_nonos` (101), `init_newlib`/`init_libc` (102) and user constructors; optional hooks depend on the SDK and configuration.

CPU0 publishes the bootstrap address with the early-dispatch marker before releasing CPU1. CPU1 enters a self-contained bootstrap copied to a private SRAM cache line. The bootstrap disables interrupts, restores CPU-local PMA and clears `LP_SYSTEM_REG_BOOT_ADDR_HP_CORE1_REG`, the CPU1 boot-address register, to acknowledge completion; CPU0 waits for that acknowledgement, then stalls CPU1. CPU0 allows 50 ms for launch-register publication, release and acknowledgement, returning as soon as the polling loop observes completion. If the deadline expires, CPU0 stalls CPU1, asserts its reset and disables its clock; system initialization then aborts instead of allowing an unprepared subcore to start later. The bootstrap uses no stack, TLS, allocator or maincore ELF function calls.

The deadline uses CPU0's cycle counter and ROM ticks/us calibration. CPU0's startup clock is fixed during this CORE-stage wait; PM initializes later in the SECONDARY stage. Unsigned elapsed-cycle subtraction handles a 32-bit counter wrap. Invalid calibration is rejected before releasing CPU1. The wait does not depend on `esp_timer`, which initializes after this hook at CORE priority 101.

The 64-byte bootstrap buffer is aligned to 64 bytes in the maincore's `.noinit` section, which is not cleared with BSS. CPU0 fills it on each startup through `CACHE_LL_L2MEM_NON_CACHE_ADDR`, bypassing the data cache. CPU1 executes the ordinary SRAM address; the copy alias does not disable CPU1 instruction fetching or prefetch. The buffer occupies a dedicated cache line.

Early dispatch also bypasses ROM's `CPU_ATTR_Cacheable` setup. Before acknowledging, the bootstrap restores the ROM’s cacheable read/write/execute mapping:

| CPU1-local CSR | Value | Purpose |
| --- | --- | --- |
| `PMAADDR15` (`0xbdf`) | `0x11ffffff` | Selects `0x40000000`–`0x4fffffff` for PMA entry 15 |
| `PMACFG15` (`0xbcf`) | `0xc000001d` | Enables the unlocked cacheable NAPOT R/W/X mapping |

PMA controls whether CPU1's ordinary SRAM accesses use the cache. Without this mapping, CPU1 can bypass the shared data cache: CPU0 may cache `ready = 0`, while CPU1 writes `ready = 1` directly to SRAM, leaving CPU0 reading zero. Restoring the cacheable mapping makes both CPUs use the shared data cache for these accesses. AMP's memory ordering and synchronization are still required. Subcore startup enables branch prediction before `main`.

CPU0 completes the bootstrap copy and executes a memory fence before releasing CPU1. CPU1 then waits while CPU0 finishes initialization. Before the application starts, CPU0 writes back the loaded image and CPU1 executes `fence.i` before jumping to its entry point.

`esp_amp_load_subcore_image_from_buffer` loads the application later. `esp_amp_start_subcore` publishes its entry and unstalls the prepared CPU1 without resetting it or running ROM startup again. With reload disabled, start requires this prepared state. With reload enabled, a managed stop holds CPU1 in reset. The next start publishes the marked bootstrap address before releasing reset, waits for a fresh acknowledgement and parks CPU1 again before handing off the new application entry. The runtime deadline uses the monotonic ESP timer so changes to the CPU clock do not change the 50 ms timeout. On timeout, CPU0 holds CPU1 in reset with its clock off and retains the loaded entry for a retry.

**External CPU1 reset/clock-control changes are unsupported. These checks cannot detect a reset pulse that has already been deasserted. An uncoordinated CPU1 reset makes maincore/shared ROM state untrusted; restart the whole CPU system rather than attempting a CPU1-only reload.**

The loader reserves the revision-selected CPU1 ROM/early-startup stack, currently 8 KiB, against maincore heap reuse. The bootstrap's small SRAM copy is separate from the loaded application image and the subcore application stack. The early-stack reservation is still required because the subcore initially inherits the ROM stack; it is a capacity reservation, not a measured peak-stack value.

After ROM transfers control to AMP, [the P4 entry code](../components/esp_amp/idf_stub/esp_system/port/soc/esp32p4/start.S) performs the following sequence:

1. Initialize `gp`, then clear BSS using subcore-local `memset`. This call uses the inherited early stack before switching `sp`.
2. Switch `sp` to `__stack_top`. Set up Picolibc TLS, or register Newlib's local finalization through local `atexit`, then run local `__libc_init_array` and constructors.
3. Enter [subcore startup](../components/esp_amp/idf_stub/esp_system/port/soc/esp32p4/startup.c), configure CPU-local vectors and interrupt routing, acknowledge the launch address and enable the FPU as configured before calling `main`. Launch acknowledgement uses the ROM launch-register helper. Software-interrupt installation uses the ROM routing and CLIC APIs listed above.
4. If HP-subcore `main` returns, execute subcore-local `exit` and finalization.

User constructors and destructors can introduce additional dependencies and must obey the same supported runtime and ROM API contracts. Private runtime state does not establish arbitrary ISR reentrancy or concurrent-call safety.
