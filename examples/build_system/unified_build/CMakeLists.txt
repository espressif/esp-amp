cmake_minimum_required(VERSION 3.16)

list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.defaults")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# SUBCORE_APP_NAME and SUBCORE_PROJECT_DIR are defined in subcore_config.cmake
# essential to include this file before project() in unified build mode
include(${CMAKE_CURRENT_LIST_DIR}/subcore/subcore_config.cmake)

list(APPEND EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/maincore
    ${SUBCORE_COMPONENT_DIRS} # make subcore sdkconfig appears in idf.py menuconfig
)

# NOTE: workaround for using `idf_build_set_property(MINIMAL_BUILD ON)`
#       in IDF v5.3 and v5.4
set(COMPONENTS maincore sub_greeting sub_main_cfg)

project(esp_amp_unified_build)
