idf_component_register(
    SRCS "main.c" "display.c" "input.c" "sdcard.c" "flasher.c" "usb_sync.c" "battery.c"
    INCLUDE_DIRS "."
    REQUIRES driver esp_lcd esp_driver_spi esp_driver_ledc esp_driver_gpio
             esp_driver_sdmmc esp_driver_usb_serial_jtag esp_adc fatfs sdmmc app_update esp_partition esp_timer
)
