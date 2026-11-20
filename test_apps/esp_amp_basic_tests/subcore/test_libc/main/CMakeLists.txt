idf_component_register(
    SRCS main.cpp test_core.cpp test_heap.c test_buffer_format.c test_syscalls.c test_init_fini.cpp test_time.c
    PRIV_INCLUDE_DIRS "../include"
    REQUIRES esp_amp
)

# GCC 15 can eliminate malloc/free pairs, including checks for allocation
# failure. These tests must exercise the allocator rather than that optimization.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL "15")
    target_compile_options(${COMPONENT_LIB} PRIVATE -fno-malloc-dce)
endif()
