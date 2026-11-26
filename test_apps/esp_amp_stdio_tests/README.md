# Subcore console tests

This local test application checks normal output, abort and assertion diagnostics using an independent UART/USB control channel, including when `CONFIG_ESP_CONSOLE_NONE` disables console output. Automatic CI uses UART0 and the basic suite; these console profiles are not a separate CI matrix.

- Default: routed output with a supplicant.
- Append `sdkconfig.unrouted` for direct output and panic diagnostics.
- Append `sdkconfig.console_none` for silent output; panic tests require the supplicant.
- UART0 is the default control channel. `sdkconfig.usb_control` sends test commands and acknowledgements through the USB Serial/JTAG driver independently of product stdio. `sdkconfig.usb_console` selects USB for product output. These settings can use the same physical connection.

For a P4 board connected through USB Serial/JTAG, activate ESP-IDF and the Python test dependencies, then run from this directory:

```sh
idf.py -B build-usb -D SDKCONFIG=sdkconfig.usb.local -D IDF_TARGET=esp32p4 -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.usb_control;sdkconfig.usb_console' build
pytest --target esp32p4 --port <usb-serial-jtag-port> --build-dir build-usb
```

To validate UART0 as the primary console and USB Serial/JTAG as the secondary output, omit `sdkconfig.usb_console` and keep `sdkconfig.usb_control`.

Append `sdkconfig.unrouted` for direct USB output. For silent output, replace `sdkconfig.usb_console` with `sdkconfig.console_none` and keep `sdkconfig.usb_control`. Use a fresh `SDKCONFIG` and build directory for each profile because defaults do not override existing values. Each profile runs three pytest cases: normal output, `abort()` and assertion; these are not Unity cases. `STDIO_CONTROL_*` messages remain visible in the silent profile because they use the explicit test channel.
