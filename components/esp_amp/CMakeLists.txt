idf_build_get_property(target IDF_TARGET)

set(srcs "")
set(includes "")
set(priv_includes "")

set(srcs_common
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp_sys_info.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp_sw_intr.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp_queue.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp_queue_pair.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp_rpmsg.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/esp_amp_utils.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/rpc/esp_amp_rpc_packet.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/rpc/esp_amp_rpc_client.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/rpc/esp_amp_rpc_server.c"

    "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_print.c"
    "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_service.c"
    "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_panic/panic_common.c"
    "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_system.c"
)

set(includes_common
    "${CMAKE_CURRENT_LIST_DIR}/include"
    "${CMAKE_CURRENT_LIST_DIR}/port/include"
    "${CMAKE_CURRENT_LIST_DIR}/system/include"
)

set(priv_includes_common
    "${CMAKE_CURRENT_LIST_DIR}/priv_include"
    "${CMAKE_CURRENT_LIST_DIR}/system/priv_include"
)

if(BOOTLOADER_BUILD)
    list(APPEND includes ${includes_common})
    list(APPEND priv_includes ${priv_includes_common})

    list(APPEND srcs
        ${srcs_common}
        "${CMAKE_CURRENT_LIST_DIR}/src/event/baremetal/esp_amp_event.c"
        "${CMAKE_CURRENT_LIST_DIR}/port/env/baremetal/esp_amp_env.c"
        "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_panic/panic_subcore.c"
        "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_stdio.c"
    )

    if(CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE)
        list(APPEND srcs
            "${CMAKE_CURRENT_LIST_DIR}/port/platform/sw_intr/pmu/esp_amp_platform_sw_intr.c"
            "${CMAKE_CURRENT_LIST_DIR}/port/platform/lp_core/esp_amp_platform.c"
        )
    else()
        list(APPEND srcs
            "${CMAKE_CURRENT_LIST_DIR}/port/platform/sw_intr/intmtx/esp_amp_platform_sw_intr.c"
            "${CMAKE_CURRENT_LIST_DIR}/port/platform/hp_core/esp_amp_platform.c"
        )
    endif()

    if(CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE)
        list(APPEND srcs
            "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_pm.c"
        )
    endif()


    list(APPEND reqs soc hal esp_app_format)
    if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
        list(APPEND reqs esptool_py esp_hal_uart)
        if(IDF_TARGET STREQUAL "esp32p4")
            list(APPEND reqs esp_hal_mspi esp_hal_usb)
            if(EXISTS "${IDF_PATH}/components/esp_hal_systimer/CMakeLists.txt")
                list(APPEND reqs esp_hal_systimer)
            endif()
        endif()
    endif()

    if(IDF_TARGET STREQUAL "esp32c6" OR IDF_TARGET STREQUAL "esp32c5")
        list(APPEND reqs ulp esp_pm)
    endif()

    idf_component_register(
        SRCS ${srcs}
        PRIV_INCLUDE_DIRS ${priv_includes}
        INCLUDE_DIRS ${includes}
        PRIV_INCLUDE_DIRS ${priv_includes}
        REQUIRES ${reqs}
    )

    if(CONFIG_COMPILER_HIDE_PATHS_MACROS)
        # The component is outside the subcore project, so IDF's project-prefix
        # map does not cover its assertion strings. Keep debug paths intact.
        target_compile_options(${COMPONENT_LIB} PRIVATE
            "-fmacro-prefix-map=${CMAKE_CURRENT_LIST_DIR}=esp_amp")
    endif()

    # Configure only the subcore build, after its Kconfig values are available.
    if(CONFIG_LIBC_PICOLIBC)
        if(CONFIG_ESP_AMP_SUBCORE_LIBC_FLOAT_FORMAT)
            set(amp_libc_format PICOLIBC_DOUBLE_PRINTF_SCANF)
        else()
            set(amp_libc_format PICOLIBC_LONG_LONG_PRINTF_SCANF)
        endif()
        idf_build_set_property(COMPILE_DEFINITIONS "${amp_libc_format}" APPEND)
        # Picolibc's GCC specs select the matching formatter at link time too.
        idf_build_set_property(LINK_OPTIONS "-D${amp_libc_format}" APPEND)
    else()
        if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
            # The maincore's nano setting must not override the subcore policy.
            idf_toolchain_remove_flags(LINK_OPTIONS "--?specs=.*nano\\.specs")
        endif()
        if(NOT CONFIG_ESP_AMP_SUBCORE_LIBC_FLOAT_FORMAT)
            if(IDF_VERSION_MAJOR GREATER_EQUAL 6)
                # Keep IDF's nosys ordering for otherwise unsupported syscalls.
                get_newlib_nano_specs_path(amp_nano_specs)
                idf_build_set_property(LINK_OPTIONS "--specs=${amp_nano_specs}" APPEND)
            else()
                idf_build_set_property(LINK_OPTIONS "--specs=nano.specs" APPEND)
            endif()
        endif()
    endif()

    if(IDF_VERSION_MAJOR GREATER_EQUAL 6 AND IDF_TARGET STREQUAL "esp32p4")
        # P4's non-OS PMU sources use MSPI LL headers, while IDF only declares
        # this hardware-support dependency for OS builds.
        idf_component_get_property(amp_hw_support esp_hw_support COMPONENT_LIB)
        idf_component_get_property(amp_mspi esp_hal_mspi COMPONENT_LIB)
        target_link_libraries(${amp_hw_support} PRIVATE ${amp_mspi})
    endif()

    if(IDF_VERSION_MAJOR GREATER_EQUAL 6 AND CONFIG_APP_BUILD_GENERATE_BINARIES)
        idf_build_get_property(project_name PROJECT_NAME)
        __idf_build_binary("${project_name}.bin" "gen_subcore_binary")
    endif()

    # lto
    if(CONFIG_ESP_AMP_SUBCORE_LTO_ENABLE)
        idf_build_set_property(COMPILE_OPTIONS "-flto=auto" APPEND)
        idf_build_set_property(COMPILE_OPTIONS "-ffat-lto-objects" APPEND)
        idf_build_set_property(COMPILE_OPTIONS "-flto-compression-level=9" APPEND)

        idf_build_get_property(current_list_of_options LINK_OPTIONS)
        set(new_list_of_options)
        foreach(option ${current_list_of_options})
            if(option STREQUAL "-fno-lto")
                list(APPEND new_list_of_options "-flto")
            else()
                list(APPEND new_list_of_options "${option}")
            endif()
        endforeach()
        idf_build_set_property(LINK_OPTIONS "${new_list_of_options}")
        idf_build_set_property(LINK_OPTIONS "-fuse-linker-plugin" APPEND)
        idf_build_set_property(LINK_OPTIONS "-ffat-lto-objects" APPEND)
        idf_build_set_property(LINK_OPTIONS "-flto-partition=max" APPEND)
    endif()

else()
    if(CONFIG_ESP_AMP_ENABLED)
        list(APPEND includes ${includes_common})
        list(APPEND priv_includes ${priv_includes_common})

        list(APPEND srcs
            ${srcs_common}
            "${CMAKE_CURRENT_LIST_DIR}/src/event/freertos/esp_amp_event.c"
            "${CMAKE_CURRENT_LIST_DIR}/port/env/freertos/esp_amp_env.c"
            "${CMAKE_CURRENT_LIST_DIR}/port/platform/hp_core/esp_amp_platform.c"

            "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_loader.c"
            "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_cpu.c"
            "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_panic/panic_maincore.c"
        )

        if(IDF_TARGET STREQUAL "esp32p4" AND CONFIG_ESP_AMP_SUBCORE_TYPE_HP_CORE)
            list(APPEND srcs "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_cpu1_bootstrap.S")
        endif()

        if(CONFIG_ESP_AMP_SUBCORE_TYPE_LP_CORE)
            list(APPEND srcs
                "${CMAKE_CURRENT_LIST_DIR}/port/platform/sw_intr/pmu/esp_amp_platform_sw_intr.c"
            )
        else()
            list(APPEND srcs
                "${CMAKE_CURRENT_LIST_DIR}/port/platform/sw_intr/intmtx/esp_amp_platform_sw_intr.c"
            )
        endif()

        if(CONFIG_ESP_AMP_SYSTEM_AUTO_LIGHT_SLEEP_SUPPORT_ENABLE)
            list(APPEND srcs
                "${CMAKE_CURRENT_LIST_DIR}/system/esp_amp_pm.c"
            )
        endif()
    endif()

    list(APPEND reqs bootloader_support esp_partition spi_flash esp_app_format)

    if(IDF_TARGET STREQUAL "esp32c6" OR IDF_TARGET STREQUAL "esp32c5")
        list(APPEND reqs ulp esp_pm)
    endif()

    if(IDF_TARGET STREQUAL "esp32p4")
        list(APPEND priv_reqs esp_timer)
    endif()

    idf_component_register(SRCS ${srcs}
        INCLUDE_DIRS ${includes}
        PRIV_INCLUDE_DIRS ${priv_includes}
        PRIV_REQUIRES ${priv_reqs}
        REQUIRES ${reqs})

    if(CONFIG_ESP_AMP_ENABLED)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC IS_MAIN_CORE)
    endif()

    idf_build_get_property(project_name PROJECT_NAME)
    idf_build_get_property(python PYTHON)
    add_custom_target(check_symbols ALL
        COMMAND ${python} ${CMAKE_CURRENT_LIST_DIR}/scripts/check_symbols.py --elf_file ${project_name}.elf
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Checking symbols"
        VERBATIM)
    add_dependencies(check_symbols app)
endif() # BOOTLOADER_BUILD

idf_component_get_property(esp_amp_reqs ${COMPONENT_NAME} REQUIRES)
message(STATUS "esp_amp_reqs: ${esp_amp_reqs}")
