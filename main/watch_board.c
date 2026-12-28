#include "watch_board.h"

#include <math.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_co5300.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_cst9217.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifdef M_PI
#undef M_PI
#endif
#include "qmi8658.h"

static const char *TAG = "watch_board";

// ------------------------------------------------------------------ Display
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_spi_done;
static uint16_t *s_fb;
static uint16_t *s_dma[2];

#define CHUNK_ROWS  16
#define CHUNK_BYTES (LCD_W * CHUNK_ROWS * 2)

static const co5300_lcd_init_cmd_t s_init_cmds[] = {
    {0xFE, (uint8_t[]){0x20}, 1, 0},
    {0x19, (uint8_t[]){0x10}, 1, 0},
    {0x1C, (uint8_t[]){0xA0}, 1, 0},
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x51, (uint8_t[]){0xE0}, 1, 0},
    {0x63, (uint8_t[]){0xFF}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x06, 0x01, 0xD7}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xD1}, 4, 600},
    {0x11, NULL, 0, 120},
    {0x29, NULL, 0, 0},
};

static bool on_spi_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *ed, void *ctx) {
    (void)io; (void)ed; (void)ctx;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_spi_done, &woken);
    return woken == pdTRUE;
}

static void co5300_cmd(uint8_t cmd, const void *param, size_t len) {
    if (!s_io) return;
    esp_lcd_panel_io_tx_param(s_io, (int)((0x02u << 24) | ((uint32_t)cmd << 8)), param, len);
}

uint16_t *watch_board_fb(void) { return s_fb; }

void watch_board_present(void) {
    if (!s_panel || !s_fb) return;
    int k = 0, pending = 0;
    for (int y = 0; y < LCD_H; y += CHUNK_ROWS, k ^= 1) {
        int rows = (LCD_H - y < CHUNK_ROWS) ? (LCD_H - y) : CHUNK_ROWS;
        if (rows & 1) rows &= ~1;
        if (rows <= 0) break;
        if (pending == 2) {
            xSemaphoreTake(s_spi_done, portMAX_DELAY);
            pending--;
        }
        memcpy(s_dma[k], s_fb + (size_t)y * LCD_W, (size_t)rows * LCD_W * 2);
        esp_lcd_panel_draw_bitmap(s_panel, 0, y, LCD_W, y + rows, s_dma[k]);
        pending++;
    }
    while (pending-- > 0) {
        xSemaphoreTake(s_spi_done, portMAX_DELAY);
    }
}

void watch_board_brightness(uint8_t level) {
    co5300_cmd(0x51, &level, 1);
}

void watch_board_idle_mode(bool eco_8col_on) {
    if (eco_8col_on) {
        co5300_cmd(0x39, NULL, 0); // MIPI DCS ENTER_IDLE_MODE (8-color low-power AOD)
    } else {
        co5300_cmd(0x38, NULL, 0); // MIPI DCS EXIT_IDLE_MODE
        co5300_cmd(0x13, NULL, 0); // MIPI DCS ENTER_NORMAL_MODE
    }
}

void watch_board_disp_sleep(bool sleep_in) {
    if (sleep_in) {
        co5300_cmd(0x28, NULL, 0); // DISPOFF
        vTaskDelay(pdMS_TO_TICKS(20));
        co5300_cmd(0x10, NULL, 0); // SLPIN
    } else {
        co5300_cmd(0x11, NULL, 0); // SLPOUT
        vTaskDelay(pdMS_TO_TICKS(120));
        co5300_cmd(0x29, NULL, 0); // DISPON
    }
}

// ------------------------------------------------------------------ Touch (CST9217 Non-Resetting Driver)
static esp_lcd_touch_handle_t s_touch;
static volatile bool s_touch_irq = false;
static bool s_touch_down = false;
static int s_last_tx = 0, s_last_ty = 0;
static int64_t s_touch_last_poll = 0;
static int64_t s_touch_valid_us = 0;

static void IRAM_ATTR touch_isr(void *arg) {
    (void)arg;
    s_touch_irq = true;
}

// Proven CST9217 packet reader matching Playground's rock-solid driver:
//   - 3 retries with required 2ms CST9217 settle delay between TX (0xD000) and RX (15 bytes)
//   - NO bogus register writes, and NEVER hard-resets the chip on a busy I2C cycle!
static esp_err_t cst9217_read_safe(esp_lcd_touch_handle_t tp) {
    uint8_t data[15] = {0};
    uint8_t reg_lo = 0x00;
    esp_err_t ret = ESP_FAIL;

    for (int retry = 0; retry < 3; retry++) {
        ret = esp_lcd_panel_io_tx_param(tp->io, 0xD0, &reg_lo, 1);
        if (ret != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
        ret = esp_lcd_panel_io_rx_param(tp->io, -1, data, sizeof(data));
        if (ret == ESP_OK) break;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (ret != ESP_OK) return ESP_FAIL;
    if (data[6] != 0xAB) return ESP_ERR_INVALID_RESPONSE;

    uint8_t pts = data[5] & 0x7F;
    if (pts > 1) pts = 1;

    portENTER_CRITICAL(&tp->data.lock);
    tp->data.points = 0;
    if (pts > 0 && (data[0] & 0x0F) == 0x06) {
        tp->data.coords[0].x = (uint16_t)(((uint16_t)data[1] << 4) | (data[3] >> 4));
        tp->data.coords[0].y = (uint16_t)(((uint16_t)data[2] << 4) | (data[3] & 0x0F));
        tp->data.coords[0].strength = data[4];
        tp->data.points = 1;
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return ESP_OK;
}

void watch_board_poll_touch(watch_touch_t *out) {
    out->touching = false;
    if (!s_touch) return;
    int64_t now = esp_timer_get_time();
    // Only hit I2C when INT actually fired or while a finger is actively held down
    // (also check raw INT low level in case an edge happened during display DMA!)
    bool int_active = (gpio_get_level(PIN_TP_INT) == 0);
    if (s_touch_irq || int_active || s_touch_down || (now - s_touch_last_poll) > 60000) {
        s_touch_irq = false;
        s_touch_last_poll = now;
        if (esp_lcd_touch_read_data(s_touch) == ESP_OK) {
            esp_lcd_touch_point_data_t pt;
            uint8_t n = 0;
            if (esp_lcd_touch_get_data(s_touch, &pt, &n, 1) == ESP_OK && n > 0) {
                s_last_tx = pt.x;
                s_last_ty = pt.y;
                s_touch_down = true;
                s_touch_valid_us = now;
            } else {
                s_touch_down = false;
            }
        } else if (s_touch_down && (now - s_touch_valid_us) > 90000) {
            s_touch_down = false;
        }
    }
    if (s_touch_down) {
        out->touching = true;
        out->x = s_last_tx;
        out->y = s_last_ty;
    }
}

// ------------------------------------------------------------------ IMU QMI8658
static qmi8658_dev_t s_imu;
static bool s_imu_ok = false;

void watch_board_imu_enable(bool on) {
    if (!s_imu_ok) return;
    qmi8658_enable_sensors(&s_imu, on ? QMI8658_ENABLE_ACCEL : QMI8658_DISABLE_ALL);
}

void watch_board_poll_imu(watch_imu_t *out) {
    memset(out, 0, sizeof(*out));
    if (!s_imu_ok) return;
    uint8_t b[6];
    if (qmi8658_read_register(&s_imu, QMI8658_AX_L, b, sizeof(b)) != ESP_OK) return;
    const float ka = 1.0f / (float)s_imu.accel_lsb_div;
    float rx = (float)(int16_t)((b[1] << 8) | b[0]) * ka;
    float ry = (float)(int16_t)((b[3] << 8) | b[2]) * ka;
    float rz = (float)(int16_t)((b[5] << 8) | b[4]) * ka;
    // Screen +X = +accelY, Screen +Y = +accelX
    out->ax = ry;
    out->ay = rx;
    out->az = rz;
    out->ok = true;
}

// ------------------------------------------------------------------ Buttons & PMIC AXP2101
static i2c_master_dev_handle_t s_pmu;

static int pmu_read(uint8_t reg) {
    uint8_t v = 0;
    if (!s_pmu || i2c_master_transmit_receive(s_pmu, &reg, 1, &v, 1, 20) != ESP_OK) return -1;
    return v;
}

static void pmu_write(uint8_t reg, uint8_t v) {
    uint8_t b[2] = {reg, v};
    if (s_pmu) i2c_master_transmit(s_pmu, b, 2, 20);
}

static void pmu_update(uint8_t reg, uint8_t keep, uint8_t set) {
    int v = pmu_read(reg);
    if (v >= 0) pmu_write(reg, (uint8_t)((v & keep) | set));
}

bool watch_board_battery_read(float *percent, bool *usb_in) {
    int s1 = pmu_read(0x00);
    int s2 = pmu_read(0x01);
    if (s1 < 0 || s2 < 0) {
        *percent = -1.0f;
        *usb_in = true;
        return false;
    }
    *usb_in = (s1 & 0x20) && !(s2 & 0x08);
    if (!(s1 & 0x08)) {
        *percent = -1.0f;
        return false;
    }
    int p = pmu_read(0xA4);
    *percent = (p < 0) ? -1.0f : (float)(p > 100 ? 100 : p);
    return p >= 0;
}

bool watch_board_boot_pressed(void) { return gpio_get_level(PIN_BOOT_BTN) == 0; }
bool watch_board_pwr_pressed(void)  { return gpio_get_level(PIN_PWR_BTN) == 1; }

// ------------------------------------------------------------------ Onboard PCF85063 RTC (0x51)
static i2c_master_dev_handle_t s_rtc;

static inline uint8_t bcd2dec(uint8_t b) { return (uint8_t)(((b >> 4) * 10) + (b & 0x0F)); }
static inline uint8_t dec2bcd(uint8_t d) { return (uint8_t)(((d / 10) << 4) | (d % 10)); }

// Portable UTC struct tm -> Unix timestamp (avoids TZ mutation!)
static time_t tm_utc_to_epoch(int y, int m, int d, int hh, int mm, int ss) {
    // Howard Hinnant civil-from-days formula
    int yr = y - (m <= 2);
    int era = (yr >= 0 ? yr : yr - 399) / 400;
    unsigned yoe = (unsigned)(yr - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int64_t days = (int64_t)era * 146097LL + (int64_t)doe - 719468LL;
    return (time_t)(days * 86400LL + (int64_t)hh * 3600LL + (int64_t)mm * 60LL + (int64_t)ss);
}

bool watch_board_has_rtc(void) { return s_rtc != NULL; }

bool watch_board_rtc_read_utc(time_t *out_utc) {
    if (!s_rtc || !out_utc) return false;
    uint8_t reg = 0x04;
    uint8_t b[7] = {0};
    if (i2c_master_transmit_receive(s_rtc, &reg, 1, b, sizeof(b), 25) != ESP_OK) return false;
    if (b[0] & 0x80) return false; // Oscillator stop flag -> time invalid
    int ss = bcd2dec(b[0] & 0x7F);
    int mm = bcd2dec(b[1] & 0x7F);
    int hh = bcd2dec(b[2] & 0x3F);
    int dd = bcd2dec(b[3] & 0x3F);
    int mo = bcd2dec(b[5] & 0x1F);
    int yr = 2000 + bcd2dec(b[6]);
    if (yr < 2025 || mo < 1 || mo > 12 || dd < 1 || dd > 31) return false;
    *out_utc = tm_utc_to_epoch(yr, mo, dd, hh, mm, ss);
    return true;
}

bool watch_board_rtc_write_utc(time_t utc) {
    if (!s_rtc) return false;
    struct tm t;
    gmtime_r(&utc, &t);
    int yr = t.tm_year + 1900;
    if (yr < 2000 || yr > 2099) return false;
    uint8_t b[8] = {
        0x04,
        dec2bcd((uint8_t)t.tm_sec) & 0x7F,
        dec2bcd((uint8_t)t.tm_min),
        dec2bcd((uint8_t)t.tm_hour),
        dec2bcd((uint8_t)t.tm_mday),
        (uint8_t)t.tm_wday,
        dec2bcd((uint8_t)(t.tm_mon + 1)),
        dec2bcd((uint8_t)(yr - 2000)),
    };
    return i2c_master_transmit(s_rtc, b, sizeof(b), 25) == ESP_OK;
}

// ------------------------------------------------------------------ True ESP32-S3 Light Sleep
watch_wake_t watch_board_light_sleep(uint64_t sleep_us) {
    if (sleep_us < 100000ULL) sleep_us = 100000ULL;

    // Hold LCD & Touch reset pins HIGH so CO5300 GRAM & CST9217 never reset in Light Sleep!
    gpio_hold_en(PIN_LCD_RST);
    gpio_hold_en(PIN_TP_RST);

    // Disable edge ISR during sleep and arm level-triggered GPIO wakeups
    if (s_touch) gpio_intr_disable(PIN_TP_INT);
    gpio_wakeup_enable(PIN_TP_INT, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(PIN_BOOT_BTN, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(PIN_PWR_BTN, GPIO_INTR_HIGH_LEVEL);

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup(sleep_us);

    esp_light_sleep_start();

    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();

    gpio_wakeup_disable(PIN_TP_INT);
    gpio_wakeup_disable(PIN_BOOT_BTN);
    gpio_wakeup_disable(PIN_PWR_BTN);
    if (s_touch) {
        // CRITICAL: gpio_wakeup_disable() clears int_type to GPIO_INTR_DISABLE!
        // Must explicitly restore GPIO_INTR_NEGEDGE so touch_isr keeps firing after Light Sleep!
        gpio_set_intr_type(PIN_TP_INT, GPIO_INTR_NEGEDGE);
        s_touch_irq = true;
        gpio_intr_enable(PIN_TP_INT);
    }

    gpio_hold_dis(PIN_LCD_RST);
    gpio_hold_dis(PIN_TP_RST);

    if (cause == ESP_SLEEP_WAKEUP_TIMER) return WATCH_WAKE_TIMER;
    if (cause == ESP_SLEEP_WAKEUP_GPIO) {
        if (gpio_get_level(PIN_PWR_BTN) == 1) return WATCH_WAKE_PWR;
        if (gpio_get_level(PIN_BOOT_BTN) == 0) return WATCH_WAKE_BOOT;
        return WATCH_WAKE_TOUCH;
    }
    return WATCH_WAKE_OTHER;
}

// ------------------------------------------------------------------ OTA Switcher
static const esp_partition_subtype_t kSlots[5] = {
    ESP_PARTITION_SUBTYPE_APP_OTA_0,
    ESP_PARTITION_SUBTYPE_APP_OTA_1,
    ESP_PARTITION_SUBTYPE_APP_OTA_2,
    ESP_PARTITION_SUBTYPE_APP_OTA_3,
    ESP_PARTITION_SUBTYPE_APP_OTA_4,
};

bool watch_board_slot_valid(int ota_idx) {
    if (ota_idx < 0 || ota_idx >= 5) return false;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, kSlots[ota_idx], NULL);
    uint8_t magic = 0;
    return p && esp_partition_read(p, 0, &magic, 1) == ESP_OK && magic == 0xE9;
}

bool watch_board_switch_to_slot(int ota_idx) {
    if (!watch_board_slot_valid(ota_idx)) return false;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, kSlots[ota_idx], NULL);
    ESP_LOGI(TAG, "Switching boot slot -> %s", p->label);
    if (esp_ota_set_boot_partition(p) == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
        return true;
    }
    return false;
}

bool watch_board_switch_next_app(void) {
    const esp_partition_t *run = esp_ota_get_running_partition();
    int cur = 4;
    if (run) {
        for (int i = 0; i < 5; i++) {
            if (run->subtype == kSlots[i]) { cur = i; break; }
        }
    }
    for (int step = 1; step < 5; step++) {
        int idx = (cur + step) % 5;
        if (watch_board_slot_valid(idx)) return watch_board_switch_to_slot(idx);
    }
    return false;
}

// ------------------------------------------------------------------ Board Init
esp_err_t watch_board_init(void) {
    // Drive speaker PA LOW immediately (audio completely unpowered!)
    const gpio_config_t pa_cfg = {
        .pin_bit_mask = 1ULL << PIN_SPK_PA,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&pa_cfg);
    gpio_set_level(PIN_SPK_PA, 0);

    // Buttons
    const gpio_config_t boot_cfg = {
        .pin_bit_mask = 1ULL << PIN_BOOT_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&boot_cfg);

    const gpio_config_t pwr_cfg = {
        .pin_bit_mask = 1ULL << PIN_PWR_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    gpio_config(&pwr_cfg);

    // I2C0 Bus
    i2c_master_bus_handle_t bus = NULL;
    const i2c_master_bus_config_t i2c_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c_cfg, &bus), TAG, "i2c");

    // CO5300 QSPI Display
    s_spi_done = xSemaphoreCreateCounting(8, 0);
    const spi_bus_config_t spi_cfg = CO5300_PANEL_BUS_QSPI_CONFIG(
        PIN_LCD_PCLK, PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3, CHUNK_BYTES);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &spi_cfg, SPI_DMA_CH_AUTO), TAG, "spi");

    esp_lcd_panel_io_spi_config_t io_cfg = CO5300_PANEL_IO_QSPI_CONFIG(PIN_LCD_CS, on_spi_done, NULL);
    io_cfg.pclk_hz = LCD_PCLK_HZ;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &s_io), TAG, "io");

    co5300_vendor_config_t vendor = {
        .init_cmds = s_init_cmds,
        .init_cmds_size = sizeof(s_init_cmds) / sizeof(s_init_cmds[0]),
        .flags = {.use_qspi_interface = 1},
    };
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_co5300(s_io, &panel_cfg, &s_panel), TAG, "co5300");
    esp_lcd_panel_set_gap(s_panel, LCD_X_GAP, 0);
    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_fb = heap_caps_calloc(LCD_W * LCD_H, sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    s_dma[0] = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    s_dma[1] = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!s_fb || !s_dma[0] || !s_dma[1]) return ESP_ERR_NO_MEM;

    // Touch CST9217
    esp_lcd_panel_io_handle_t tp_io = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_cfg = ESP_LCD_TOUCH_IO_I2C_CST9217_CONFIG();
    tp_io_cfg.scl_speed_hz = 400000;
    if (esp_lcd_new_panel_io_i2c(bus, &tp_io_cfg, &tp_io) == ESP_OK) {
        const esp_lcd_touch_config_t tp_cfg = {
            .x_max = LCD_W,
            .y_max = LCD_H,
            .rst_gpio_num = PIN_TP_RST,
            .int_gpio_num = PIN_TP_INT,
            .levels = {.reset = 0, .interrupt = 0},
            .flags = {.swap_xy = 0, .mirror_x = 1, .mirror_y = 1},
        };
        if (esp_lcd_touch_new_i2c_cst9217(tp_io, &tp_cfg, &s_touch) == ESP_OK) {
            s_touch->read_data = cst9217_read_safe;
            esp_err_t e = gpio_install_isr_service(0);
            if (e == ESP_OK || e == ESP_ERR_INVALID_STATE) {
                gpio_set_intr_type(PIN_TP_INT, GPIO_INTR_NEGEDGE);
                gpio_isr_handler_add(PIN_TP_INT, touch_isr, NULL);
                gpio_intr_enable(PIN_TP_INT);
            }
            ESP_LOGI(TAG, "CST9217 touch ready");
        }
    }

    // IMU QMI8658 (accel-only at low ODR for minimal awake power; disabled during Light Sleep!)
    if (qmi8658_init(&s_imu, bus, QMI8658_ADDRESS_HIGH) == ESP_OK) {
        qmi8658_set_accel_range(&s_imu, QMI8658_ACCEL_RANGE_4G);
        qmi8658_set_accel_odr(&s_imu, QMI8658_ACCEL_ODR_62_5HZ);
        qmi8658_enable_sensors(&s_imu, QMI8658_ENABLE_ACCEL);
        s_imu_ok = true;
        ESP_LOGI(TAG, "QMI8658 accel ready (low-ODR)");
    }

    // PMIC AXP2101
    if (i2c_master_probe(bus, 0x34, 50) == ESP_OK) {
        const i2c_device_config_t dev = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = 0x34,
            .scl_speed_hz = 400000,
        };
        if (i2c_master_bus_add_device(bus, &dev, &s_pmu) == ESP_OK) {
            pmu_update(0x50, 0xF0, 0x10);
            pmu_update(0x30, (uint8_t)~0x02, 0x0D);
            pmu_update(0x68, 0xFF, 0x01);
            float pct = -1.0f; bool usb = true;
            watch_board_battery_read(&pct, &usb);
            ESP_LOGI(TAG, "AXP2101 ready: bat %.0f%% USB %s", pct, usb ? "in" : "out");
        }
    }

    // Auto-probe onboard PCF85063 hardware RTC at 0x51
    if (i2c_master_probe(bus, 0x51, 50) == ESP_OK) {
        const i2c_device_config_t rtc_dev = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = 0x51,
            .scl_speed_hz = 400000,
        };
        if (i2c_master_bus_add_device(bus, &rtc_dev, &s_rtc) == ESP_OK) {
            ESP_LOGI(TAG, "PCF85063 hardware RTC detected at 0x51!");
        }
    } else {
        ESP_LOGI(TAG, "No PCF85063 at 0x51 (using ESP32-S3 RTC + NTP)");
    }

    return ESP_OK;
}
