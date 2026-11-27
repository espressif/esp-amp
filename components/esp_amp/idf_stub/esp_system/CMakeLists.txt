set(srcs
    "syscalls.c"
)

if(CONFIG_LIBC_PICOLIBC)
    # The non-OS libc component is header-only. Keep errno in the subcore's TLS
    # and provide the accessor selected by IDF's Picolibc toolchain flags.
    list(APPEND srcs "${IDF_PATH}/components/esp_libc/src/picolibc/errno.c")
endif()

if(CONFIG_ESP_AMP_SUBCORE_USE_ARITH64)
    list(APPEND srcs "arith64.c")
endif()

set(esp_amp_system_priv_includes "${CMAKE_CURRENT_LIST_DIR}/../../priv_include")
if(IDF_TARGET STREQUAL "esp32p4")
    list(APPEND esp_amp_system_priv_includes "${IDF_PATH}/components/riscv")
    list(APPEND srcs
        "port/soc/esp32p4/portasm.S"
        "port/soc/esp32p4/start.S"
        "port/soc/esp32p4/startup.c"
        "port/soc/esp32p4/port.c"

        "${IDF_PATH}/components/riscv/interrupt_clic.c"
        "${IDF_PATH}/components/riscv/interrupt.c"
        "${IDF_PATH}/components/riscv/vectors_clic.S"
        "port/soc/esp32p4/vectors_baremetal.S"
        "${IDF_PATH}/components/esp_system/port/arch/riscv/esp_ipc_isr_handler.S"
    )
endif()

set(esp_amp_linker_fragments "app.lf")
if(IDF_VERSION_MAJOR GREATER_EQUAL 6 AND CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE AND CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE)
    list(APPEND esp_amp_linker_fragments "lp_idf6.lf")
endif()

idf_component_register(
    SRCS ${srcs}
    PRIV_INCLUDE_DIRS ${esp_amp_system_priv_includes}
    REQUIRES hal riscv esp_rom
    LDFRAGMENTS ${esp_amp_linker_fragments}
)

include(${CMAKE_CURRENT_LIST_DIR}/ld/ld.cmake)

target_link_libraries(${COMPONENT_LIB} INTERFACE m)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u subcore_panic_dump")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_amp_include_syscalls_impl")

if(CONFIG_ESP_AMP_SUBCORE_USE_ARITH64)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __absvdi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __ashldi3")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __ashrdi3")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __clzsi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __clzdi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __ctzsi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __ctzdi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __divmoddi4")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __divdi3")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __ffsdi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __lshrdi3")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __moddi3")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __popcountsi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __popcountdi2")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __udivdi3")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u __umoddi3")
endif()
