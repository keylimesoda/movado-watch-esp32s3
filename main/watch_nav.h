#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "watch_dial.h"

// Actions emitted by the pure watch navigation state machine (100% host-testable!)
typedef enum {
    WNAV_ACT_NONE = 0,
    WNAV_ACT_PREFS_CHANGED,     // Finish or idle mode changed -> save to NVS
    WNAV_ACT_SYNC_NTP,          // User tapped NTP SYNC in drawer
    WNAV_ACT_SLEEP_NOW,         // User pressed PWR (or tapped SLEEP NOW) -> enter Light Sleep
    WNAV_ACT_SWITCH_NEXT_APP,   // User held BOOT+PWR chord -> switch to next OTA slot
    WNAV_ACT_SWITCH_SLOT_0,     // Drawer -> HEX
    WNAV_ACT_SWITCH_SLOT_1,     // Drawer -> PLAY
    WNAV_ACT_SWITCH_SLOT_2,     // Drawer -> GEM
    WNAV_ACT_SWITCH_SLOT_3,     // Drawer -> MUSE
    WNAV_ACT_REFRESH_BATTERY,   // Date peek opened -> refresh battery readout
} watch_nav_action_t;

typedef struct {
    // Physical button state with full arming/chord lockout
    bool prev_boot;
    bool prev_pwr;
    bool boot_armed;            // Must see released before firing single-button action
    bool pwr_armed;
    bool chord_seen;
    bool chord_fired;
    int64_t chord_start_us;

    // Touch gesture state
    bool touching;              // Debounced logical touch-down state
    int x0, y0;
    int last_x, last_y;
    int max_travel_px;
    int64_t down_us;
    int64_t last_seen_us;
    bool gesture_consumed;      // Swipe or long-press already fired during this contact
    bool suppress_tap_only;     // Wake touch: suppresses stationary date tap, still allows swipe!
    bool touch_wait_release;    // Must see touch lift cleanly (e.g. right after wake if desired)

    // UI timers
    int64_t last_activity_us;
    int64_t peek_until_us;
    int64_t toast_until_us;
    bool drawer_dirty;
} watch_nav_t;

void watch_nav_init(watch_nav_t *nav, int64_t now_us);

// Call right after returning from Light Sleep so held wake buttons/touches NEVER double-fire!
void watch_nav_on_wake(watch_nav_t *nav, watch_view_t *view,
                       int wake_cause, bool boot_dn, bool pwr_dn, int64_t now_us);

// Step navigation state machine once per frame; mutates `view` and returns any side-effect action
watch_nav_action_t watch_nav_step(watch_nav_t *nav, watch_view_t *view,
                                  bool boot_dn, bool pwr_dn,
                                  bool touch_dn, int tx, int ty,
                                  int64_t now_us);

// Returns true when idle timeout has elapsed and no finger/button is active
bool watch_nav_should_sleep(const watch_nav_t *nav, const watch_view_t *view,
                            bool boot_dn, bool pwr_dn, int64_t now_us,
                            int64_t awake_timeout_us);
