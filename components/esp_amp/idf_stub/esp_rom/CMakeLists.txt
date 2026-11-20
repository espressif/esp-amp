set(includes
    ${IDF_PATH}/components/esp_rom/include
    ${IDF_PATH}/components/esp_rom/${IDF_TARGET}
)

if("${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" VERSION_EQUAL "5.3")
    list(APPEND includes
        ${IDF_PATH}/components/esp_rom/include/${IDF_TARGET}
    )
endif()

if("${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" VERSION_GREATER "5.3")
    list(APPEND includes
        ${IDF_PATH}/components/esp_rom/${IDF_TARGET}/include
        ${IDF_PATH}/components/esp_rom/${IDF_TARGET}/include/${IDF_TARGET}
    )
endif()

idf_component_register(INCLUDE_DIRS ${includes})

function(rom_linker_script name)
    target_linker_script(${COMPONENT_LIB} INTERFACE "${IDF_PATH}/components/esp_rom/${IDF_TARGET}/ld/${IDF_TARGET}.rom.${name}.ld")
endfunction()

if(IDF_TARGET STREQUAL "esp32p4")
    # IDF renamed the P4 ROM scripts when rev 3 became the default. Select the
    # same ROM revision as the main application, including on older IDF releases.
    set(rom_revision "")
    set(rom_dir "${IDF_PATH}/components/esp_rom/${IDF_TARGET}/ld")
    if(EXISTS "${rom_dir}/${IDF_TARGET}.rom.eco0_4.ld")
        if(CONFIG_ESP32P4_SELECTS_REV_LESS_V3)
            set(rom_revision "eco0_4.")
        endif()
    elseif(EXISTS "${rom_dir}/${IDF_TARGET}.rom.eco5.ld" AND NOT CONFIG_ESP32P4_SELECTS_REV_LESS_V3)
        set(rom_revision "eco5.")
    endif()
    target_linker_script(${COMPONENT_LIB} INTERFACE "${rom_dir}/${IDF_TARGET}.rom.${rom_revision}ld")

    rom_linker_script("api")
    # ROM libc and compiler helpers can call the maincore's shared syscall table,
    # including abort from checked arithmetic. Use the toolchain implementations
    # so the subcore owns its runtime state and error handling.
endif()
