cmake_minimum_required(VERSION 3.16)

list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.defaults")

# This example uses the ESP-AMP component already present in this checkout.
include("${CMAKE_CURRENT_LIST_DIR}/../../../../components/esp_amp/cmake/subcore_project.cmake")

# SUBCORE_APP_NAME is defined in subcore_config.cmake
set(PROJECT_VER "1.0")

# NOTE: workaround for using `idf_build_set_property(MINIMAL_BUILD ON)`
#       in IDF v5.3 and v5.4
set(COMPONENTS main greeting)

project(subcore_separate_build)
