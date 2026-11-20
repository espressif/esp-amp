cmake_minimum_required(VERSION 3.16)

list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.defaults")

list(APPEND EXTRA_COMPONENT_DIRS
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# NOTE: workaround for using `idf_build_set_property(MINIMAL_BUILD ON)`
#       in IDF v5.3 and v5.4
set(COMPONENTS main)

project(esp_amp_separate_build)
