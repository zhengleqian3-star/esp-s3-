idf_component_register(
    SRCS "tf_fast_format.c"
    INCLUDE_DIRS "include"
    REQUIRES driver sdmmc fatfs esp_timer app_update esp_partition bootloader_support
)
