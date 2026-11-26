# Hardware support sources include these declarations even in non-OS builds.
idf_component_register(INCLUDE_DIRS
    "${IDF_PATH}/components/efuse/include"
    "${IDF_PATH}/components/efuse/${IDF_TARGET}/include")
