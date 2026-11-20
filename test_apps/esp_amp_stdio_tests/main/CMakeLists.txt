idf_component_register(SRCS main.c PRIV_INCLUDE_DIRS ".."
    REQUIRES esp_amp esp_driver_uart esp_driver_usb_serial_jtag)
esp_amp_add_subcore_project(subcore_stdio_console "${CMAKE_CURRENT_LIST_DIR}/../subcore" EMBED)
