cmake_minimum_required(VERSION 3.16)

list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.defaults")

list(APPEND EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/maincore
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# SUBCORE_APP_NAME and SUBCORE_PROJECT_DIR are defined in subcore_config.cmake
# essential to include this file before project() in unified build mode
include(${CMAKE_CURRENT_LIST_DIR}/subcore/subcore_config.cmake)

# NOTE: workaround for using `idf_build_set_property(MINIMAL_BUILD ON)`
#       in IDF v5.3 and v5.4
set(COMPONENTS maincore)

project(esp_amp_rpc_maincore_client_subcore_server)
