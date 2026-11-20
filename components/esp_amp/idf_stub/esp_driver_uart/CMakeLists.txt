# LP shared headers use UART wakeup types, but the HP FreeRTOS UART driver
# must not be linked into the bare-metal subcore.
if(EXISTS "${IDF_PATH}/components/esp_hal_uart/CMakeLists.txt")
    set(uart_hal esp_hal_uart)
else()
    set(uart_hal hal)
endif()
idf_component_register(
    INCLUDE_DIRS "${IDF_PATH}/components/esp_driver_uart/include"
    REQUIRES ${uart_hal})
