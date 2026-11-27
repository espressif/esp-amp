idf_component_register(SRCS "maincore.c" "lifecycle.c" "clients.c"
                            "test_loader.c" "test_queue.c" "test_rpmsg.c" "test_rpc.c"
                            "test_system.c" "test_panic.c" "test_sys_info.c" "test_event.c" "test_sw_intr.c"
                       PRIV_INCLUDE_DIRS "." ".." REQUIRES esp_amp esp_timer unity WHOLE_ARCHIVE)
if(CONFIG_ESP_AMP_SUBCORE_RELOAD)
    idf_component_get_property(amp_dir esp_amp COMPONENT_DIR)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${amp_dir}/priv_include")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_amp_system_service_print"
                          "-Wl,--wrap=esp_amp_env_queue_create" "-Wl,--wrap=esp_amp_env_queue_recv")
    if(CONFIG_IDF_TARGET_ESP32P4)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ets_set_appcpu_boot_addr")
    endif()
endif()
esp_amp_add_subcore_project(reload_a "${CMAKE_CURRENT_SOURCE_DIR}/../subcore/a" EMBED)
esp_amp_add_subcore_project(reload_b "${CMAKE_CURRENT_SOURCE_DIR}/../subcore/b" PARTITION TYPE data SUBTYPE 0x40)
