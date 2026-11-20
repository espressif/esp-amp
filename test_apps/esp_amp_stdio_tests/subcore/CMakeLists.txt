cmake_minimum_required(VERSION 3.16)

if(NOT SUBCORE_BUILD)
    return()
endif()

include("${ESP_AMP_COMPONENT_DIR}/cmake/subcore_project.cmake")
set(PROJECT_VER "1.0")
project(subcore_stdio_console)
