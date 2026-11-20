cmake_minimum_required(VERSION 3.16)

list(PREPEND SDKCONFIG_DEFAULTS "$ENV{IDF_PATH}/tools/test_apps/configs/sdkconfig.debug_helpers" "sdkconfig.defaults")

if(EXISTS "$ENV{IDF_PATH}/tools/test_apps/components/test_utils")
    set(esp_amp_test_components_dir "$ENV{IDF_PATH}/tools/test_apps/components")
else()
    set(esp_amp_test_components_dir "$ENV{IDF_PATH}/tools/unit-test-app/components")
endif()

list(APPEND EXTRA_COMPONENT_DIRS
    "${esp_amp_test_components_dir}"
    ${CMAKE_CURRENT_LIST_DIR}/maincore
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

file(GLOB SUBCORE_PROJECT_FILES "${CMAKE_CURRENT_LIST_DIR}/subcore/*/subcore_config.cmake")

foreach(SUBCORE_PROJECT_CMAKE IN LISTS SUBCORE_PROJECT_FILES)
    include(${SUBCORE_PROJECT_CMAKE})
endforeach()

# NOTE: workaround for using `idf_build_set_property(MINIMAL_BUILD ON)`
#       in IDF v5.3 and v5.4
set(COMPONENTS maincore)

project(esp_amp_basic_tests)
