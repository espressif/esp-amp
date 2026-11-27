idf_component_register(SRCS "../../subcore.c" PRIV_INCLUDE_DIRS "../../.." REQUIRES esp_amp)
target_compile_definitions(${COMPONENT_LIB} PRIVATE RELOAD_IMAGE_ID=1)
