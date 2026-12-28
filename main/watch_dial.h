#pragma once

#include <stdbool.h>
#include <stdint.h>

#define WATCH_W  466
#define WATCH_H  466
#define WATCH_CX 233
#define WATCH_CY 233
#define WATCH_R  232

typedef enum {
    WATCH_FINISH_GOLD = 0,     // 18k Brushed Yellow Gold (Classic Movado Museum)
    WATCH_FINISH_PLATINUM = 1, // Mirror Rhodium Silver
    WATCH_FINISH_ROSE = 2,     // 18k Warm Rose Gold
    WATCH_FINISH_STEALTH = 3,  // Smoked Gunmetal Chrome
    WATCH_FINISH_COUNT = 4,
} watch_finish_t;

typedef enum {
    WATCH_IDLE_AOD_ECO = 0,    // 2 min 16-bit Static AOD -> auto-cascade to CO5300 0x39 Eco 8-Color!
    WATCH_IDLE_ECO_8COL = 1,   // Immediate CO5300 hardware 0x39 Eco 8-Color + Light Sleep
    WATCH_IDLE_BLK_SLEEP = 2,  // Display OFF (0x28/0x10) + ESP32 Light Sleep
    WATCH_IDLE_COUNT = 3,
} watch_idle_mode_t;

typedef struct {
    // Current civil time
    int hour;         // 0..23
    int min;          // 0..59
    int sec;          // 0..59
    float subsec;     // 0.0 .. <1.0 for silky sweep second hand when awake
    int wday;         // 0=SUN .. 6=SAT
    int mday;         // 1..31
    int month;        // 1..12
    bool time_valid;  // true once synced via RTC or NTP

    // Visual & power state
    watch_finish_t finish;
    watch_idle_mode_t idle_mode;
    bool awake;              // true = active luster + sweep sec; false = static 2-hand AOD
    bool eco_8col_active;    // true when rendering 1-bit-calibrated silhouette for CO5300 0x39
    bool show_peek;          // fleeting date/battery micro-peek on tap
    bool show_finish_toast;  // brief finish name pill right after swiping finishes
    bool drawer_open;        // smoked-glass settings & app-switcher drawer
    int  drawer_pressed;     // pressed button ID (-1 = none)
    bool syncing_ntp;        // subtle pulsing indicator while syncing Wi-Fi NTP

    // Live IMU metallic skylight vector while awake (normalized-ish [-1..1])
    float light_x;
    float light_y;

    // Burn-in protection pixel shift applied in static AOD (-2..+2 px)
    int shift_x;
    int shift_y;

    // Battery telemetry
    float battery_pct; // -1 if unknown
    bool usb_in;

    // Populated OTA slots (0=Hex, 1=Play, 2=Gemini, 3=Muse)
    bool slot_valid[4];
} watch_view_t;

// Drawer interactive hit targets
typedef enum {
    WD_NONE = -1,
    WD_FIN_GOLD = 0,
    WD_FIN_PLAT,
    WD_FIN_ROSE,
    WD_FIN_DARK,
    WD_IDLE_FULL,
    WD_IDLE_ECO8,
    WD_IDLE_OFF,
    WD_ACT_SYNC,
    WD_ACT_SLEEP,
    WD_OTA_HEX,
    WD_OTA_PLAY,
    WD_OTA_GEMINI,
    WD_OTA_MUSE,
    WD_COUNT,
} watch_drawer_btn_t;

// Render full 466x466 RGB565 (big-endian/swapped for CO5300) frame
void watch_dial_render(const watch_view_t *v, uint16_t *fb);

// Hit-test drawer buttons (returns WD_NONE if outside)
watch_drawer_btn_t watch_drawer_hit(int x, int y);
