/*
 * Pocket MultiBoot Custom Bootloader for Badge-5 LCD v2 (ESP32-S3)
 * Hold Button A (GPIO 1), Button B (GPIO 48), or Encoder Press (GPIO 39)
 * for ~150ms at power-on to enter the SD Card Multi-OS Launcher ('launcher' / test).
 */
#include <stdbool.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_rom_gpio.h"
#include "esp_rom_caps.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "bootloader_init.h"
#include "bootloader_utility.h"
#include "bootloader_common.h"
#include "bootloader_flash_priv.h"

#define MULTIBOOT_FLAG_ADDR   0x00E6F000U
#define MULTIBOOT_FLAG_MAGIC  0x4F4F424DU /* "MBOO" little-endian */

static const char *TAG = "boot";

static int select_partition_number(bootloader_state_t *bs);
static int selected_boot_partition(const bootloader_state_t *bs);

static void setup_btn_input(uint32_t pin)
{
    esp_rom_gpio_pad_select_gpio(pin);
    gpio_ll_input_enable(&GPIO, pin);
    esp_rom_gpio_pad_pullup_only(pin);
}

static bool check_usb_magic_flag(void)
{
    uint32_t val = 0;
    if (bootloader_flash_read(MULTIBOOT_FLAG_ADDR, &val, sizeof(val), false) == ESP_OK &&
        val == MULTIBOOT_FLAG_MAGIC) {
        bootloader_flash_erase_sector(MULTIBOOT_FLAG_ADDR / 4096U);
        esp_rom_printf("MULTIBOOT_USB_MAGIC_TRIGGERED!\n");
        return true;
    }
    return false;
}

static bool check_multiboot_trigger(void)
{
    // Badge-5 LCD v2 non-strapping buttons (all active LOW):
    // GPIO 1 = Btn A, GPIO 48 = Btn B, GPIO 39 = Encoder Press
    const uint32_t pins[3] = { 1, 48, 39 };
    for (int i = 0; i < 3; i++) {
        setup_btn_input(pins[i]);
    }
    esp_rom_delay_us(10000); // 10 ms pull-up settle

    int v0 = gpio_ll_get_level(&GPIO, 1);
    int v1 = gpio_ll_get_level(&GPIO, 48);
    int v2 = gpio_ll_get_level(&GPIO, 39);
    esp_rom_printf("MULTIBOOT_CHECK: io1=%d io48=%d io39=%d\n", v0, v1, v2);

    bool any_pressed = (v0 == 0 || v1 == 0 || v2 == 0);
    if (!any_pressed) {
        return false;
    }

    // Confirm held for 150 ms to avoid noise
    for (int t = 0; t < 15; t++) {
        esp_rom_delay_us(10000);
        if (gpio_ll_get_level(&GPIO, 1) == 0 ||
            gpio_ll_get_level(&GPIO, 48) == 0 ||
            gpio_ll_get_level(&GPIO, 39) == 0) {
            continue;
        }
        return false;
    }
    esp_rom_printf("MULTIBOOT_TRIGGERED!\n");
    return true;
}

void __attribute__((noreturn)) call_start_cpu0(void)
{
    if (bootloader_init() != ESP_OK) {
        bootloader_reset();
    }

#ifdef CONFIG_BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP
    bootloader_utility_load_boot_image_from_deep_sleep();
#endif

    bootloader_state_t bs = {0};
    int boot_index = select_partition_number(&bs);
    if (boot_index == INVALID_INDEX) {
        bootloader_reset();
    }

#if CONFIG_SECURE_ENABLE_TEE
    bootloader_utility_load_tee_image(&bs);
#endif

    bootloader_utility_load_boot_image(&bs, boot_index);
}

static int select_partition_number(bootloader_state_t *bs)
{
    if (!bootloader_utility_load_partition_table(bs)) {
        ESP_LOGE(TAG, "load partition table error!");
        return INVALID_INDEX;
    }
    return selected_boot_partition(bs);
}

static int selected_boot_partition(const bootloader_state_t *bs)
{
    int boot_index = bootloader_utility_get_selected_boot_partition(bs);
    if (boot_index == INVALID_INDEX) {
        return boot_index;
    }
    if (esp_rom_get_reset_reason(0) != RESET_REASON_CORE_DEEP_SLEEP) {
        if (bs->test.offset != 0 && (check_usb_magic_flag() || check_multiboot_trigger())) {
            ESP_LOGW(TAG, "MultiBoot trigger -> booting launcher!");
            return TEST_APP_INDEX;
        }
    }
    return boot_index;
}

#if CONFIG_LIBC_NEWLIB
struct _reent *__getreent(void)
{
    return _GLOBAL_REENT;
}
#endif
