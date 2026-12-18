#pragma once

// Badge-5 LCD v2 (ESP32-S3 N16R8) hardware pinout
// Verified directly from Pocket-OS-Badge5-v2-Empty-0.7.0-b5.empty.1 (pocket_terminal.bin)

// ST7789 240x320 Display (SPI2_HOST)
#define PIN_LCD_MOSI        9
#define PIN_LCD_SCLK        10
#define PIN_LCD_CS          11
#define PIN_LCD_DC          12
#define PIN_LCD_RST         46
#define PIN_LCD_BL          14

#define LCD_H_RES           240
#define LCD_V_RES           320

// Auxiliary output pins initialized low by badge_board::powerOn()
#define PIN_AUX_OUT_3       3
#define PIN_AUX_OUT_4       4

// Battery ADC & Charging Status (verified from pocket_terminal.bin)
#define PIN_VBAT_ADC        7    // ADC1_CHANNEL_6 (1:1 resistor divider -> Vbat = Vadc * 2)
#define PIN_CHG_STAT        42   // Active LOW when charging

// SD Card (1-bit SDMMC with internal pull-ups)
#define PIN_SD_CLK          45
#define PIN_SD_CMD          47
#define PIN_SD_D0           21

// Inputs (active LOW, internal pull-up enabled)
#define PIN_ENC_A           38
#define PIN_ENC_B           40
#define PIN_BTN_OK          39   // Rotary encoder push button (Confirm)
#define PIN_BTN_A           1    // Button A (Back / Also Bootloader Launcher trigger!)
#define PIN_BTN_B           48   // Button B (Home / Refresh)

// SD card paths
#define SD_MOUNT_POINT      "/sdcard"
#define OS_DIR_PATH         "/sdcard/OS"
#define NVS_DIR_PATH        "/sdcard/OS/.nvs"
#define ACTIVE_OS_FILE      "/sdcard/OS/.active_os"
#define HISTORY_FILE        "/sdcard/OS/.history"
#define FAVORITES_FILE      "/sdcard/OS/.favorites"
