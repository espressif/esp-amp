# System

## Overview

ESP-AMP System component provides APIs to manage subcore, including starting and stopping subcore, loading subcore firmware to DRAM, dealing with subcore panic, and routing subcore printf messages to maincore console.

## Design

### Subcore Supplicant

ESP-AMP offers an optional maincore supplicant task for subcore requests and panic handling. Enable `CONFIG_ESP_AMP_SYSTEM_ENABLE_SUPPLICANT` to create its static task and shared service queue. Enable `CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT` to forward normal subcore output to the maincore console.

The supplicant is disabled by default. Its maincore RAM budget includes a 2 KiB static task stack, the FreeRTOS task control block and service state. The shared queue reserves sixteen 128-byte packet slots (2 KiB), plus descriptors, queue configuration and SysInfo metadata. Task storage is static and queue storage comes from reserved shared memory. Flash usage depends on the SDK and linked console backend; use the application's ELF/map for the actual footprint.

### Subcore Print Workflow

Subcore `printf()` is wrapped by `esp_amp_subcore_printf()`, which formats characters and passes them to `subcore_putchar()`. The output path depends on the routing option, queue readiness and subcore type:

1. `virtqueue_send_char()`: with `CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT=y` and a ready service queue, buffered text goes to the maincore supplicant and its console. Packet boundaries do not add newlines.
2. LP direct output: with routing disabled or the queue unready, `subcore_uart_putchar()` uses the configured HP UART or initialized LP console backend.
3. HP direct output: with routing disabled or the queue unready, `subcore_uart_putchar()` writes to the selected UART or USB Serial/JTAG FIFO.

`ESP_EARLY_LOGx` uses the direct path regardless of queue readiness.

![subcore print workflow](./imgs/subcore_print_workflow.png)

The maincore initializes the console. P4 direct output uses the selected UART or USB Serial/JTAG FIFO, including a secondary USB console, with a 10 ms limit per FIFO wait. LP direct output uses the configured HP UART (UART0 by default) or the initialized LP console backend. During automatic light sleep, direct HP UART access requires HP resources to remain awake and sleep-time code/data to reside in RTC RAM.

In unified builds, the maincore and HP subcore share IDF console options, including `CONFIG_ESP_CONSOLE_UART_NUM`. These options do not independently select a dedicated HP-subcore UART; changing the console UART also changes the maincore selection.

`CONFIG_ESP_CONSOLE_NONE` suppresses normal, early and panic text while retaining panic notification and stored diagnostics. Direct output can interleave with maincore output; a busy or disconnected console can drop text. See [Subcore Text Output](#subcore-text-output) for formatting and buffering limits.

### Subcore Panic Handling

Apart from routing subcore printf messages, another important role of subcore supplicant is to handle subcore panic in maincore app. When the subcore panics, its handler stores the stack and registers in shared memory and notifies the maincore through a software interrupt. The maincore supplicant prints the diagnostic information.

Examples of panic handling are printing subcore panic information, reloading subcore firmware, reseting shared memory or reseting the entire system. The default panic handler we offer simply prints subcore panic information. It is a weak function and can be overwritten by your own implementation. Note that panic handling operations can be either time-consuming (print panic information) or involving APIs not available in ISR context (memory operation), the panic handler is postponed to task context and executed by subcore supplicant. 

## Usage

### Bare-metal Runtime Interfaces

The subcore has a private libc runtime without a file-descriptor backend or process signals. `read`, `write`, `fstat`, `close`, `lseek` and `kill` return `-1` with `ENOSYS`; `getpid` returns `1`. AMP text output uses its own transport, independently of descriptor I/O.

Enable `CONFIG_ESP_AMP_SUBCORE_ENABLE_HEAP` for `malloc`/`realloc`/`free` and libc functions that allocate internally, such as Newlib's `rand`. The allocator is bounded by the reserved subcore heap and reports exhaustion with `ENOMEM`. Heap operations require a single execution context and are unsupported from interrupts or concurrent callers; do not adjust the heap break directly while libc owns allocations.

For HP-subcore hardware ROM calls, shared-state ownership and early startup, see [ROM API Boundaries](rom_api.md).

### Libc Buffer Formatting

`CONFIG_ESP_AMP_SUBCORE_LIBC_FLOAT_FORMAT` controls `sprintf`/`snprintf`/`vsnprintf` formatting, defaulting to integer-only on LP subcores and floating-point on HP subcores. It does not change the maincore libc or hardware FPU settings. Check the resulting ELF/map against the subcore memory reservation before enabling floating-point formatting on an LP target.

These buffer-formatting functions remain in libc and are not redirected by AMP's stdio output wrappers. For example, the RPMsg subcore uses `snprintf` to prepare messages, and the RPC subcore uses `vsnprintf` to build request data.

Picolibc retains `long long` formatting in integer mode and uses its double-precision formatter when enabled. Newlib selects nano or full libc respectively; nano does not support 64-bit integer formats, and floating-point formatting requires the subcore heap. This option does not extend AMP's separate diagnostic formatter described below.

### Subcore Text Output

The subcore redirects `printf`, `vprintf`, `fprintf`, `puts`, `putchar`, `putc`, and `fputc` to AMP's text transport. `fprintf` and `putc`/`fputc` accept `stdout` and `stderr`; other streams fail with `-1`/`EOF` and `EBADF`. `puts` appends a newline. Character output converts its argument to `unsigned char` and returns that value. Successful wrappers preserve `errno`.

The local formatter deliberately supports a subset of C printf:

| Conversion | Supported behavior |
| --- | --- |
| `d`, `i`, `u`, `x`, `X` | Signed/unsigned integers; `l` and `ll`; signed minima and unsigned maxima |
| `s`, `c`, `%%` | Narrow text/characters and a literal percent; null strings print `<null>` |
| `p` | `0x` followed by eight zero-padded hex digits on supported 32-bit targets |
| `D`, `U`, `S`, `C` | Legacy aliases for `d`, `u`, `s`, `c` |
| `b`, `B` | Legacy bit diagnostics: least-significant bit first, `.` for zero; width selects 1–64 bits, default 32 or 64 with `ll` |

Integer/text fields accept literal decimal widths and `-` for left alignment; `0` pads integers without a precision. Integer precision selects minimum digits, string precision limits bytes, and zero precision suppresses zero integers or string bytes. Width and precision are bounded to 1024. Pointer precision and character precision are unsupported. Floating-point conversions, `%n`, dynamic `*` fields, other flags/modifiers, malformed formats and out-of-range fields return `-1` with `EINVAL`; any already-emitted prefix remains. This is not the full libc printf contract.

A successful return counts formatted characters, not confirmed delivery. Routed text is buffered until a newline or a full queue packet; the maincore console controls newline translation. Embedded NUL bytes are ignored and queue exhaustion can drop text. Normal output requires one execution context and is unsupported from interrupts or concurrent callers.

### Load Subcore

Use `esp_amp_load_subcore_image_from_partition()` for a flash partition. The loader checks all segment extents against the partition size before writing SRAM. For an image in memory, use `esp_amp_load_subcore_image_from_buffer(data, size)` in either configuration. Pass the actual number of readable bytes and keep them unchanged until the call returns.

### Stop, reload and start

Enable `CONFIG_ESP_AMP_SUBCORE_RELOAD` with the System supplicant enabled and automatic light sleep off. Run the sequence from one maincore task.

1. Set application queues down and notify tasks waiting for replies.
2. Call `esp_amp_stop_subcore()`. Success means the core is held and the built-in System queue can be reused. On timeout, retry stop before reusing memory.
3. Stop or finish callbacks and DMA, and return local TX and RX borrows before reusing their memory. A held borrow permits hardware stop but makes managed transport teardown return `ESP_ERR_NOT_FINISHED`. Remove old endpoints, deinitialize RPMsg, then deinitialize its queue pair. Initialize the queue pair and RPMsg again, load the chosen image, then call `esp_amp_start_subcore()`. Reload even when restarting the same image to restore its initial data. On P4, a bootstrap timeout leaves CPU1 in reset and the loaded image available for a start retry.
4. Wait for the new service to signal ready before sending work. See the [RPMsg reload example](../examples/rpmsg_send_recv/README.md#reload-the-subcore).

Reload mode keeps the HP SRAM reserved for the subcore image across loads. LP subcore images can reside entirely in RTC RAM or use both RTC RAM and HP SRAM. With reload disabled, a one-shot load that uses HP SRAM may give unused memory back to the maincore heap, so a second load is rejected.

### Subcore Panic Handling

To check whether subcore has panicked:

``` c
bool esp_amp_subcore_panic(void);
```

To overwrite the default subcore panic handler, define the following function in the maincore app. The handler runs in the supplicant task. In reload mode, notify the lifecycle task and return so stop can finish. The recorded panic and its dump remain readable after stopping the subcore until its next start. You can call the default handler to print the dump:

``` c
// your own implementation of subcore panic handler
void esp_amp_subcore_panic_handler(void)
{
    printf("subcore panic\n");
    esp_amp_subcore_panic_handler_default();
}
```

### Route Subcore Console

Enable `CONFIG_ESP_AMP_SYSTEM_ENABLE_SUPPLICANT` and `CONFIG_ESP_AMP_ROUTE_SUBCORE_PRINT`, then use the supported stdio functions.

### Kconfig Options

* `CONFIG_ESP_AMP_SYSTEM_ENABLE_SUPPLICANT`: Create a daemon task on maincore side to handle subcore panic and route subcore printf messages to subcore supplicant on maincore side.
* `ESP_AMP_ROUTE_SUBCORE_PRINT`: Route subcore printf messages to subcore supplicant on maincore side.
