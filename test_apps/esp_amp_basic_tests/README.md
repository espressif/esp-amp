| Supported Targets | ESP32-C5 | ESP32-C6 | ESP32-P4 |
| ----------------- | ----- | ----- | ----- |

pytest --target <target>

## Runtime coverage

The [libc tests](subcore/test_libc/main/) cover syscall failure behavior, Newlib caller-errno isolation, heap bounds, buffer formatting and initialization/finalization. On P4, the syscall case checks whether subcore calls reach the probed ROM syscall slots. The [stdio test](maincore/test_stdio_main.c) checks that subcore startup preserves the maincore ROM print hook and that the tested output paths leave it unused. These checks cover the exercised calls and slots.
