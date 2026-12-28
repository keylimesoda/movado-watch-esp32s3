#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

// Waveshare ESP32-S3-Touch-AMOLED-1.75C verified pinout
#define LCD_W 466
#define LCD_H 466

#define PIN_LCD_CS   12
#define PIN_LCD_PCLK 38
#define PIN_LCD_D0    4
#define PIN_LCD_D1    5
#define PIN_LCD_D2    6
#define PIN_LCD_D3    7
#define PIN_LCD_RST   1
#define LCD_X_GAP     6
#define LCD_PCLK_HZ  (40 * 1000 * 1000)

#define PIN_I2C_SCL  14
#define PIN_I2C_SDA  15
#define PIN_TP_RST    2
#define PIN_TP_INT   11
#define PIN_BOOT_BTN  0
#define PIN_PWR_BTN   3
#define PIN_SPK_PA   46

typedef struct {
    bool touching;
    int x, y;
} watch_touch_t;

typedef struct {
    bool ok;
    float ax, ay, az;
} watch_imu_t;

typedef enum {
    WATCH_WAKE_TIMER = 0,
    WATCH_WAKE_TOUCH,
    WATCH_WAKE_BOOT,
    WATCH_WAKE_PWR,
    WATCH_WAKE_OTHER,
} watch_wake_t;

esp_err_t watch_board_init(void);

// Single synchronous framebuffer (zero background task -> 100% safe for Light Sleep!)
uint16_t *watch_board_fb(void);
void watch_board_present(void);
void watch_board_brightness(uint8_t level);
void watch_board_idle_mode(bool eco_8col_on);   // CO5300 0x39 IDMON / 0x38 IDMOFF
void watch_board_disp_sleep(bool sleep_in);     // CO5300 0x28+0x10 / 0x11+0x29

// Touch, IMU & Buttons
void watch_board_poll_touch(watch_touch_t *out);
void watch_board_imu_enable(bool on);
void watch_board_poll_imu(watch_imu_t *out);
bool watch_board_boot_pressed(void);
bool watch_board_pwr_pressed(void);

// PMIC AXP2101 Battery
bool watch_board_battery_read(float *percent, bool *usb_in);

// Onboard PCF85063 Hardware RTC (I2C 0x51, auto-probed)
bool watch_board_has_rtc(void);
bool watch_board_rtc_read_utc(time_t *out_utc);
bool watch_board_rtc_write_utc(time_t utc);

// True ESP32-S3 Light Sleep (wakes on Timer, Touch IRQ, BOOT, or PWR)
watch_wake_t watch_board_light_sleep(uint64_t sleep_us);

// Multi-slot OTA Switcher (0=Hex, 1=Playground, 2=Gemini, 3=Muse, 4=Watch)
bool watch_board_slot_valid(int ota_idx);
bool watch_board_switch_to_slot(int ota_idx);
bool watch_board_switch_next_app(void);
