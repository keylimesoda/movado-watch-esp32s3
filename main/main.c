#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "watch_board.h"
#include "watch_dial.h"
#include "watch_ntp.h"

static const char *TAG = "movado";

// Brightness levels (CO5300 DCS 0x51)
#define BRI_AWAKE     232
#define BRI_AOD_FULL   46
#define BRI_AOD_ECO8   64   // Crisp glow in 8-color hardware idle mode
#define AWAKE_TIMEOUT_US    (10000000LL) // 10s awake before gliding into static AOD
#define PEEK_TIMEOUT_US     (3800000LL)  // 3.8s fleeting date/battery peek on crystal tap
#define ECO_CASCADE_MINS    2            // Auto-cascade AOD Full -> Solid Eco 8-Color after 2 mins!

// Burn-in protection micro-orbit (±2 px rotating each minute in static AOD!)
static const int8_t kShiftX[8] = { 0,  1,  2,  1,  0, -1, -2, -1};
static const int8_t kShiftY[8] = {-2, -1,  0,  1,  2,  1,  0, -1};

static watch_view_t s_view;

static void prefs_load(void) {
    nvs_handle_t h;
    if (nvs_open("mwatch", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "finish", &v) == ESP_OK && v >= 0 && v < WATCH_FINISH_COUNT) {
            s_view.finish = (watch_finish_t)v;
        }
        if (nvs_get_i32(h, "idle", &v) == ESP_OK && v >= 0 && v < WATCH_IDLE_COUNT) {
            s_view.idle_mode = (watch_idle_mode_t)v;
        }
        nvs_close(h);
    }
}

static void prefs_save(void) {
    nvs_handle_t h;
    if (nvs_open("mwatch", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "finish", (int32_t)s_view.finish);
        nvs_set_i32(h, "idle", (int32_t)s_view.idle_mode);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void init_time_from_rtc_or_nvs(void) {
    // Pacific Time (America/Los_Angeles)
    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
    tzset();

    time_t utc = 0;
    if (watch_board_rtc_read_utc(&utc)) {
        struct timeval tv = {.tv_sec = utc, .tv_usec = 0};
        settimeofday(&tv, NULL);
        s_view.time_valid = true;
        ESP_LOGI(TAG, "Loaded accurate time from PCF85063 RTC: %lld", (long long)utc);
        return;
    }

    // Fallback: check if ESP32 system clock is already valid (e.g. warm reboot from another slot!)
    time(&utc);
    if (utc > 1735689600LL) {
        s_view.time_valid = true;
        return;
    }

    // Fallback: last synced timestamp from NVS (so hands immediately show a sensible pose before NTP)
    nvs_handle_t h;
    int64_t saved = 0;
    if (nvs_open("mwatch", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_i64(h, "last_utc", &saved) == ESP_OK && saved > 1735689600LL) {
            struct timeval tv = {.tv_sec = (time_t)saved, .tv_usec = 0};
            settimeofday(&tv, NULL);
        }
        nvs_close(h);
    }
    s_view.time_valid = false;
}

static void refresh_clock_fields(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm lt;
    localtime_r(&tv.tv_sec, &lt);
    if (lt.tm_year + 1900 < 2025) {
        // Classic watchmaker's 10:10 display until synced
        s_view.hour = 10;
        s_view.min = 10;
        s_view.sec = 0;
        s_view.subsec = 0.0f;
        s_view.wday = 0;
        s_view.mday = 27;
        s_view.month = 12;
    } else {
        s_view.hour = lt.tm_hour;
        s_view.min = lt.tm_min;
        s_view.sec = lt.tm_sec;
        s_view.subsec = (float)tv.tv_usec / 1000000.0f;
        s_view.wday = lt.tm_wday;
        s_view.mday = lt.tm_mday;
        s_view.month = lt.tm_mon + 1;
    }
}

static void render_and_present(void) {
    watch_dial_render(&s_view, watch_board_fb());
    watch_board_present();
}

static void ramp_brightness(uint8_t from, uint8_t to, int steps, int step_ms) {
    for (int i = 1; i <= steps; i++) {
        int val = (int)from + ((int)to - (int)from) * i / steps;
        if (val < 0) val = 0;
        if (val > 255) val = 255;
        watch_board_brightness((uint8_t)val);
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }
}

static void run_ntp_sync_with_ui(void) {
    s_view.syncing_ntp = true;
    s_view.drawer_open = false;
    s_view.awake = true;
    s_view.eco_8col_active = false;
    refresh_clock_fields();
    render_and_present();

    bool ok = watch_ntp_sync_once(6500);
    s_view.syncing_ntp = false;
    if (ok) s_view.time_valid = true;
    refresh_clock_fields();
    render_and_present();
}

// ============================================================================
// Enter Low-Power Static Mode & ESP32-S3 Light Sleep Loop
// Returns only when user wakes the watch (Touch, BOOT, or PWR)!
// ============================================================================
static watch_wake_t run_low_power_sleep_loop(void) {
    // Wait briefly until fingers/buttons are released so GPIO wakeup doesn't bounce
    for (int i = 0; i < 40; i++) {
        watch_touch_t t;
        watch_board_poll_touch(&t);
        if (!t.touching && !watch_board_boot_pressed() && !watch_board_pwr_pressed()) break;
        vTaskDelay(pdMS_TO_TICKS(25));
    }

    s_view.drawer_open = false;
    s_view.show_peek = false;
    s_view.awake = false;
    watch_board_imu_enable(false);

    bool in_eco_now = false;
    int aod_minutes_elapsed = 0;

    if (s_view.idle_mode == WATCH_IDLE_BLK_SLEEP) {
        // Pure dark standby (~1.2 mA): fade out & power down AMOLED panel
        ramp_brightness(BRI_AWAKE, 0, 10, 20);
        watch_board_disp_sleep(true);
        ESP_LOGI(TAG, "Entered BLK SLEEP (AMOLED off + ESP32 Light Sleep)");
    } else if (s_view.idle_mode == WATCH_IDLE_ECO_8COL) {
        // Immediate solid Eco 8-Color (CO5300 0x39 + Light Sleep)
        ramp_brightness(BRI_AWAKE, BRI_AOD_ECO8, 10, 20);
        s_view.eco_8col_active = true;
        in_eco_now = true;
        refresh_clock_fields();
        int orb = s_view.min & 7;
        s_view.shift_x = kShiftX[orb];
        s_view.shift_y = kShiftY[orb];
        render_and_present();
        watch_board_idle_mode(true);
        watch_board_brightness(BRI_AOD_ECO8);
        ESP_LOGI(TAG, "Entered ECO 8-COLOR AOD (CO5300 0x39 + ESP32 Light Sleep)");
    } else {
        // Stage 1: Full 16-bit dimmed Movado static GRAM -> auto-cascades to Eco 8-Color after 2 mins!
        ramp_brightness(BRI_AWAKE, BRI_AOD_FULL, 12, 20);
        s_view.eco_8col_active = false;
        in_eco_now = false;
        refresh_clock_fields();
        int orb = s_view.min & 7;
        s_view.shift_x = kShiftX[orb];
        s_view.shift_y = kShiftY[orb];
        render_and_present();
        ESP_LOGI(TAG, "Entered FULL-COLOR AOD (cascades to Eco 8-Color in %d min)", ECO_CASCADE_MINS);
    }

    watch_wake_t wake = WATCH_WAKE_OTHER;
    for (;;) {
        uint64_t sleep_us = 60ULL * 1000000ULL;
        if (s_view.idle_mode == WATCH_IDLE_BLK_SLEEP) {
            sleep_us = 3600ULL * 1000000ULL;
        } else {
            struct timeval tv;
            gettimeofday(&tv, NULL);
            int rem_s = 60 - (int)(tv.tv_sec % 60);
            int64_t rem_us = (int64_t)rem_s * 1000000LL - (int64_t)tv.tv_usec + 25000LL;
            if (rem_us < 250000LL) rem_us += 60000000LL;
            sleep_us = (uint64_t)rem_us;
        }

        wake = watch_board_light_sleep(sleep_us);

        if (wake == WATCH_WAKE_TIMER) {
            if (s_view.idle_mode != WATCH_IDLE_BLK_SLEEP) {
                aod_minutes_elapsed++;
                refresh_clock_fields();
                int orb = s_view.min & 7;
                s_view.shift_x = kShiftX[orb];
                s_view.shift_y = kShiftY[orb];

                // Stage 1 -> Stage 2 automatic cascade into Solid Eco 8-Color after 2 minutes!
                if (s_view.idle_mode == WATCH_IDLE_AOD_ECO && !in_eco_now && aod_minutes_elapsed >= ECO_CASCADE_MINS) {
                    s_view.eco_8col_active = true;
                    in_eco_now = true;
                    render_and_present();
                    watch_board_idle_mode(true);
                    watch_board_brightness(BRI_AOD_ECO8);
                    ESP_LOGI(TAG, "Cascaded to ECO 8-COLOR AOD after %d min", aod_minutes_elapsed);
                } else {
                    render_and_present();
                }
            }
            continue;
        }
        break;
    }

    // Restore full luminous Awake Mode cleanly!
    s_view.awake = true;
    s_view.eco_8col_active = false;
    s_view.shift_x = 0;
    s_view.shift_y = 0;
    watch_board_imu_enable(true);
    watch_board_battery_read(&s_view.battery_pct, &s_view.usb_in);
    refresh_clock_fields();

    if (s_view.idle_mode == WATCH_IDLE_BLK_SLEEP) {
        watch_board_brightness(0);
        watch_board_disp_sleep(false);
        render_and_present();
        ramp_brightness(0, BRI_AWAKE, 8, 16);
    } else if (in_eco_now) {
        watch_board_idle_mode(false);
        render_and_present();
        ramp_brightness(BRI_AOD_ECO8, BRI_AWAKE, 8, 16);
    } else {
        render_and_present();
        ramp_brightness(BRI_AOD_FULL, BRI_AWAKE, 8, 16);
    }
    return wake;
}

void app_main(void) {
    esp_err_t nvs_e = nvs_flash_init();
    if (nvs_e == ESP_ERR_NVS_NO_FREE_PAGES || nvs_e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    memset(&s_view, 0, sizeof(s_view));
    s_view.finish = WATCH_FINISH_GOLD;
    s_view.idle_mode = WATCH_IDLE_AOD_ECO;
    s_view.awake = true;
    s_view.drawer_pressed = WD_NONE;
    s_view.light_x = -0.4f;
    s_view.light_y = -0.35f;
    s_view.battery_pct = -1.0f;

    prefs_load();
    ESP_ERROR_CHECK(watch_board_init());

    for (int i = 0; i < 4; i++) {
        s_view.slot_valid[i] = watch_board_slot_valid(i);
    }
    watch_board_battery_read(&s_view.battery_pct, &s_view.usb_in);

    init_time_from_rtc_or_nvs();
    refresh_clock_fields();
    watch_board_brightness(BRI_AWAKE);
    render_and_present();

    // If cold boot without valid hardware RTC time, run quick one-shot NTP sync then kill Wi-Fi!
    if (!s_view.time_valid) {
        run_ntp_sync_with_ui();
    }

    int64_t last_activity_us = esp_timer_get_time();
    int64_t peek_until_us = 0;
    int64_t toast_until_us = 0;
    int64_t last_bat_us = last_activity_us;

    // Touch gesture tracking (rock-solid separation between stationary Tap vs Swipe!)
    bool was_touching = false;
    int touch_x0 = 0, touch_y0 = 0, touch_last_x = 0, touch_last_y = 0;
    int max_travel_px = 0;
    int64_t touch_down_us = 0;
    int64_t touch_last_seen_us = 0;
    bool gesture_consumed = false;
    bool suppress_tap_only = false; // True for a wake touch: ignores stationary tap, STILL allows swipe!

    // Button edge & BOOT+PWR chord tracking (clean lock-out until both release!)
    bool prev_boot = false, prev_pwr = false;
    int64_t chord_start_us = 0;
    bool chord_seen = false;
    bool chord_switched = false;

    // Smooth IMU light vector filter + drawer dirty flag
    float filt_lx = -0.40f, filt_ly = -0.35f;
    bool drawer_dirty = true;
    bool prev_drawer_open = false;
    int prev_drawer_pressed = WD_NONE;
    int prev_drawer_min = -1;

    for (;;) {
        int64_t now_us = esp_timer_get_time();

        // --- 1. Physical Buttons & BOOT+PWR Chord ---
        bool boot_dn = watch_board_boot_pressed();
        bool pwr_dn  = watch_board_pwr_pressed();

        if (boot_dn && pwr_dn) {
            if (!chord_seen) {
                chord_seen = true;
                chord_start_us = now_us;
            }
            if (!chord_switched && (now_us - chord_start_us) > 280000LL) {
                // Holding both buttons >= 280ms -> cycle directly to next OTA app!
                chord_switched = true;
                watch_board_switch_next_app();
            }
        } else if (chord_seen) {
            // One or both buttons released after a chord: wait until BOTH are up,
            // then toggle the menu ONCE (never pop ON then immediately OFF!)
            if (!boot_dn && !pwr_dn) {
                if (!chord_switched) {
                    s_view.drawer_open = !s_view.drawer_open;
                    s_view.drawer_pressed = WD_NONE;
                    drawer_dirty = true;
                    last_activity_us = now_us;
                }
                chord_seen = false;
                chord_switched = false;
                chord_start_us = 0;
            }
        } else {
            if (prev_boot && !boot_dn) {
                // Short BOOT press alone: toggle Control & App Switcher drawer
                s_view.drawer_open = !s_view.drawer_open;
                s_view.drawer_pressed = WD_NONE;
                drawer_dirty = true;
                last_activity_us = now_us;
            }
            if (prev_pwr && !pwr_dn) {
                if (s_view.drawer_open) {
                    s_view.drawer_open = false;
                    drawer_dirty = true;
                    last_activity_us = now_us;
                } else {
                    // Instant glide into Low-Power Static Idle!
                    watch_wake_t w = run_low_power_sleep_loop();
                    now_us = esp_timer_get_time();
                    last_activity_us = now_us;
                    if (w == WATCH_WAKE_BOOT) { s_view.drawer_open = true; drawer_dirty = true; }
                    was_touching = false;
                    gesture_consumed = false;
                    suppress_tap_only = (w == WATCH_WAKE_TOUCH);
                    prev_boot = watch_board_boot_pressed();
                    prev_pwr = watch_board_pwr_pressed();
                    continue;
                }
            }
        }
        prev_boot = boot_dn;
        prev_pwr = pwr_dn;

        // --- 2. Touch Gestures & Drawer Controls (zero Tap/Swipe confusion!) ---
        watch_touch_t t;
        watch_board_poll_touch(&t);
        if (t.touching) {
            last_activity_us = now_us;
            touch_last_seen_us = now_us;
            if (!was_touching) {
                was_touching = true;
                touch_x0 = touch_last_x = t.x;
                touch_y0 = touch_last_y = t.y;
                max_travel_px = 0;
                touch_down_us = now_us;
                gesture_consumed = false;
                if (s_view.drawer_open) {
                    s_view.drawer_pressed = (int)watch_drawer_hit(t.x, t.y);
                    drawer_dirty = true;
                }
            } else {
                touch_last_x = t.x;
                touch_last_y = t.y;
                int dx = touch_last_x - touch_x0;
                int dy = touch_last_y - touch_y0;
                int tr = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
                if (tr > max_travel_px) max_travel_px = tr;

                if (s_view.drawer_open) {
                    int hp = (int)watch_drawer_hit(t.x, t.y);
                    if (hp != s_view.drawer_pressed) {
                        s_view.drawer_pressed = hp;
                        drawer_dirty = true;
                    }
                } else if (!gesture_consumed) {
                    if (abs(dx) >= 38 && abs(dx) > (int)(abs(dy) * 1.15f)) {
                        // Immediate live horizontal swipe -> cycles collector finishes under your finger!
                        int dir = (dx < 0) ? 1 : (WATCH_FINISH_COUNT - 1);
                        s_view.finish = (watch_finish_t)((s_view.finish + dir) % WATCH_FINISH_COUNT);
                        prefs_save();
                        s_view.show_peek = false;
                        s_view.show_finish_toast = true;
                        toast_until_us = now_us + 2000000LL;
                        gesture_consumed = true;
                        suppress_tap_only = false;
                    } else if (dy <= -46 && abs(dy) > (int)(abs(dx) * 1.15f)) {
                        // Immediate live swipe UP -> opens Control & App Switcher Drawer!
                        s_view.drawer_open = true;
                        s_view.drawer_pressed = WD_NONE;
                        s_view.show_finish_toast = false;
                        drawer_dirty = true;
                        gesture_consumed = true;
                        suppress_tap_only = false;
                    } else if ((now_us - touch_down_us) > 480000LL && max_travel_px < 20) {
                        // Stationary long press opens Control & App Switcher Drawer
                        gesture_consumed = true;
                        suppress_tap_only = false;
                        s_view.drawer_open = true;
                        s_view.drawer_pressed = WD_NONE;
                        s_view.show_finish_toast = false;
                        drawer_dirty = true;
                    }
                }
            }
        } else if (was_touching && (now_us - touch_last_seen_us) >= 55000LL) {
            // Finger genuinely lifted (past 55ms glitch debounce)
            was_touching = false;
            int dx = touch_last_x - touch_x0;
            int dy = touch_last_y - touch_y0;
            int64_t dur_us = touch_last_seen_us - touch_down_us;
            if (s_view.drawer_open && !gesture_consumed) {
                watch_drawer_btn_t hit = watch_drawer_hit(touch_last_x, touch_last_y);
                s_view.drawer_pressed = WD_NONE;
                drawer_dirty = true;
                if (hit == WD_NONE) {
                    s_view.drawer_open = false;
                } else if (hit >= WD_FIN_GOLD && hit <= WD_FIN_DARK) {
                    s_view.finish = (watch_finish_t)(hit - WD_FIN_GOLD);
                    prefs_save();
                } else if (hit >= WD_IDLE_FULL && hit <= WD_IDLE_OFF) {
                    s_view.idle_mode = (watch_idle_mode_t)(hit - WD_IDLE_FULL);
                    prefs_save();
                } else if (hit == WD_ACT_SYNC) {
                    run_ntp_sync_with_ui();
                    last_activity_us = esp_timer_get_time();
                } else if (hit == WD_ACT_SLEEP) {
                    watch_wake_t w = run_low_power_sleep_loop();
                    now_us = esp_timer_get_time();
                    last_activity_us = now_us;
                    if (w == WATCH_WAKE_BOOT) { s_view.drawer_open = true; drawer_dirty = true; }
                    was_touching = false;
                    gesture_consumed = false;
                    suppress_tap_only = (w == WATCH_WAKE_TOUCH);
                    continue;
                } else if (hit >= WD_OTA_HEX && hit <= WD_OTA_MUSE) {
                    watch_board_switch_to_slot(hit - WD_OTA_HEX);
                }
            } else if (!gesture_consumed) {
                if (dy <= -34 && abs(dy) > (int)(abs(dx) * 1.2f)) {
                    // Quick flick UP -> Drawer
                    s_view.drawer_open = true;
                    s_view.drawer_pressed = WD_NONE;
                    s_view.show_finish_toast = false;
                    drawer_dirty = true;
                } else if (abs(dx) >= 28 && abs(dx) > (int)(abs(dy) * 1.2f)) {
                    // Quick horizontal flick -> Cycle finishes!
                    int dir = (dx < 0) ? 1 : (WATCH_FINISH_COUNT - 1);
                    s_view.finish = (watch_finish_t)((s_view.finish + dir) % WATCH_FINISH_COUNT);
                    prefs_save();
                    s_view.show_peek = false;
                    s_view.show_finish_toast = true;
                    toast_until_us = now_us + 2000000LL;
                } else if (!suppress_tap_only && max_travel_px <= 16 && dur_us <= 320000LL) {
                    // Strictly stationary quick tap -> toggle fleeting Date + Battery peek!
                    s_view.show_finish_toast = false;
                    if (s_view.show_peek) {
                        s_view.show_peek = false;
                    } else {
                        watch_board_battery_read(&s_view.battery_pct, &s_view.usb_in);
                        s_view.show_peek = true;
                        peek_until_us = now_us + PEEK_TIMEOUT_US;
                    }
                }
            }
            suppress_tap_only = false;
            last_activity_us = now_us;
        }

        if (s_view.show_peek && now_us > peek_until_us) {
            s_view.show_peek = false;
        }
        if (s_view.show_finish_toast && now_us > toast_until_us) {
            s_view.show_finish_toast = false;
        }

        // --- 3. Auto-Transition to Static Low-Power Idle after 10s ---
        int64_t idle_limit = s_view.drawer_open ? (AWAKE_TIMEOUT_US * 2) : AWAKE_TIMEOUT_US;
        if (!was_touching && !boot_dn && !pwr_dn && (now_us - last_activity_us) >= idle_limit) {
            watch_wake_t w = run_low_power_sleep_loop();
            now_us = esp_timer_get_time();
            last_activity_us = now_us;
            if (w == WATCH_WAKE_BOOT) { s_view.drawer_open = true; drawer_dirty = true; }
            was_touching = false;
            gesture_consumed = false;
            suppress_tap_only = (w == WATCH_WAKE_TOUCH);
            continue;
        }

        if ((now_us - last_bat_us) > 4000000LL) {
            last_bat_us = now_us;
            watch_board_battery_read(&s_view.battery_pct, &s_view.usb_in);
        }

        refresh_clock_fields();

        // --- 4. Render: Ultra-Snappy Drawer (100 Hz touch) OR Silky ~35 FPS Spring Drive Watch! ---
        if (s_view.drawer_open) {
            if (drawer_dirty || !prev_drawer_open ||
                s_view.drawer_pressed != prev_drawer_pressed ||
                s_view.min != prev_drawer_min) {
                render_and_present();
                drawer_dirty = false;
                prev_drawer_open = true;
                prev_drawer_pressed = s_view.drawer_pressed;
                prev_drawer_min = s_view.min;
            }
            vTaskDelay(pdMS_TO_TICKS(10)); // 100 Hz instant touch polling!
        } else {
            prev_drawer_open = false;
            watch_imu_t imu;
            watch_board_poll_imu(&imu);
            if (imu.ok) {
                float tx = -0.35f + imu.ax * 0.95f;
                float ty = -0.35f + imu.ay * 0.95f;
                filt_lx = filt_lx * 0.78f + tx * 0.22f;
                filt_ly = filt_ly * 0.78f + ty * 0.22f;
                s_view.light_x = filt_lx;
                s_view.light_y = filt_ly;
            }
            render_and_present();
            // Zero artificial delay beyond 1 tick -> continuous ~32-36 FPS Spring Drive glide!
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}
