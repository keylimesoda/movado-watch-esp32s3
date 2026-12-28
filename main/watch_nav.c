#include "watch_nav.h"

#include <stdlib.h>
#include <string.h>

// Wake cause constants matching watch_board.h (kept decoupled for host unit testing)
#define NAV_WAKE_TIMER 0
#define NAV_WAKE_TOUCH 1
#define NAV_WAKE_BOOT  2
#define NAV_WAKE_PWR   3

#define CHORD_SWITCH_US    280000LL
#define TOUCH_RELEASE_US    65000LL   // 65ms release debounce absorbs brief I2C hiccups
#define LONG_PRESS_US      460000LL
#define TAP_MAX_DUR_US     340000LL
#define TAP_MAX_TRAVEL_PX      18
#define SWIPE_LIVE_X_PX        42
#define SWIPE_LIVE_Y_PX        48
#define SWIPE_FLICK_X_PX       28
#define SWIPE_FLICK_Y_PX       34
#define PEEK_DUR_US       3800000LL
#define TOAST_DUR_US      2000000LL

void watch_nav_init(watch_nav_t *nav, int64_t now_us) {
    memset(nav, 0, sizeof(*nav));
    nav->boot_armed = true;
    nav->pwr_armed  = true;
    nav->last_activity_us = now_us;
    nav->drawer_dirty = true;
}

void watch_nav_on_wake(watch_nav_t *nav, watch_view_t *view,
                       int wake_cause, bool boot_dn, bool pwr_dn, int64_t now_us) {
    nav->last_activity_us = now_us;
    nav->prev_boot = boot_dn;
    nav->prev_pwr  = pwr_dn;
    // CRITICAL: Any button still held right after waking is DISARMED until released,
    // so releasing the wake button NEVER immediately toggles the drawer back off!
    nav->boot_armed = !boot_dn;
    nav->pwr_armed  = !pwr_dn;
    nav->chord_seen = (boot_dn && pwr_dn);
    nav->chord_fired = false;
    nav->chord_start_us = nav->chord_seen ? now_us : 0;

    nav->touching = false;
    nav->gesture_consumed = false;
    nav->touch_wait_release = false;
    nav->suppress_tap_only = (wake_cause == NAV_WAKE_TOUCH);
    nav->max_travel_px = 0;

    view->show_peek = false;
    view->show_finish_toast = false;
    view->drawer_pressed = WD_NONE;

    if (wake_cause == NAV_WAKE_BOOT && !pwr_dn) {
        view->drawer_open = true;
        nav->drawer_dirty = true;
    } else {
        view->drawer_open = false;
    }
}

watch_nav_action_t watch_nav_step(watch_nav_t *nav, watch_view_t *view,
                                  bool boot_dn, bool pwr_dn,
                                  bool touch_dn, int tx, int ty,
                                  int64_t now_us) {
    watch_nav_action_t act = WNAV_ACT_NONE;

    // ------------------------------------------------------------------
    // 1. Physical Buttons & BOOT+PWR Chord (rock-solid release lockout)
    // ------------------------------------------------------------------
    if (boot_dn || pwr_dn) {
        nav->last_activity_us = now_us;
    }

    if (boot_dn && pwr_dn) {
        if (!nav->chord_seen) {
            nav->chord_seen = true;
            nav->chord_fired = false;
            nav->chord_start_us = now_us;
        }
        // Disarm single-button release handlers for the remainder of this chord!
        nav->boot_armed = false;
        nav->pwr_armed  = false;
        if (!nav->chord_fired && (now_us - nav->chord_start_us) >= CHORD_SWITCH_US) {
            nav->chord_fired = true;
            act = WNAV_ACT_SWITCH_NEXT_APP;
        }
    } else if (nav->chord_seen) {
        // Wait until BOTH buttons are completely released before acting or re-arming!
        if (!boot_dn && !pwr_dn) {
            if (!nav->chord_fired) {
                view->drawer_open = !view->drawer_open;
                view->drawer_pressed = WD_NONE;
                view->show_peek = false;
                view->show_finish_toast = false;
                nav->drawer_dirty = true;
            }
            nav->chord_seen = false;
            nav->chord_fired = false;
            nav->chord_start_us = 0;
            nav->boot_armed = true;
            nav->pwr_armed  = true;
        }
    } else {
        // Single-button edges only fire if that button was armed before press!
        if (nav->prev_boot && !boot_dn) {
            if (nav->boot_armed) {
                view->drawer_open = !view->drawer_open;
                view->drawer_pressed = WD_NONE;
                view->show_peek = false;
                view->show_finish_toast = false;
                nav->drawer_dirty = true;
            }
            nav->boot_armed = true;
        }
        if (nav->prev_pwr && !pwr_dn) {
            if (nav->pwr_armed) {
                if (view->drawer_open) {
                    view->drawer_open = false;
                    view->drawer_pressed = WD_NONE;
                    nav->drawer_dirty = true;
                } else {
                    act = WNAV_ACT_SLEEP_NOW;
                }
            }
            nav->pwr_armed = true;
        }
        if (!boot_dn) nav->boot_armed = true;
        if (!pwr_dn)  nav->pwr_armed  = true;
    }

    nav->prev_boot = boot_dn;
    nav->prev_pwr  = pwr_dn;
    if (act != WNAV_ACT_NONE) return act;

    // ------------------------------------------------------------------
    // 2. Touch Gestures & Drawer Controls (zero Tap/Swipe confusion!)
    // ------------------------------------------------------------------
    if (touch_dn) {
        nav->last_activity_us = now_us;
        nav->last_seen_us = now_us;

        if (!nav->touching) {
            nav->touching = true;
            nav->x0 = nav->last_x = tx;
            nav->y0 = nav->last_y = ty;
            nav->max_travel_px = 0;
            nav->down_us = now_us;
            nav->gesture_consumed = false;
            if (view->drawer_open) {
                view->drawer_pressed = (int)watch_drawer_hit(tx, ty);
                nav->drawer_dirty = true;
            }
        } else {
            nav->last_x = tx;
            nav->last_y = ty;
            int dx = nav->last_x - nav->x0;
            int dy = nav->last_y - nav->y0;
            int tr = (abs(dx) > abs(dy)) ? abs(dx) : abs(dy);
            if (tr > nav->max_travel_px) nav->max_travel_px = tr;

            if (view->drawer_open) {
                if (!nav->gesture_consumed && dy >= SWIPE_LIVE_Y_PX &&
                    abs(dy) > (int)(abs(dx) * 1.2f)) {
                    // Swipe DOWN cleanly closes the drawer!
                    view->drawer_open = false;
                    view->drawer_pressed = WD_NONE;
                    nav->drawer_dirty = true;
                    nav->gesture_consumed = true;
                } else {
                    int hp = (int)watch_drawer_hit(tx, ty);
                    if (hp != view->drawer_pressed) {
                        view->drawer_pressed = hp;
                        nav->drawer_dirty = true;
                    }
                }
            } else if (!nav->gesture_consumed) {
                if (abs(dx) >= SWIPE_LIVE_X_PX && abs(dx) > (int)(abs(dy) * 1.15f)) {
                    // Immediate live horizontal swipe -> cycles finishes right under your finger!
                    int dir = (dx < 0) ? 1 : (WATCH_FINISH_COUNT - 1);
                    view->finish = (watch_finish_t)((view->finish + dir) % WATCH_FINISH_COUNT);
                    view->show_peek = false;
                    view->show_finish_toast = true;
                    nav->toast_until_us = now_us + TOAST_DUR_US;
                    nav->gesture_consumed = true;
                    nav->suppress_tap_only = false;
                    act = WNAV_ACT_PREFS_CHANGED;
                } else if (dy <= -SWIPE_LIVE_Y_PX && abs(dy) > (int)(abs(dx) * 1.15f)) {
                    // Immediate live swipe UP -> opens Control & App Switcher Drawer!
                    view->drawer_open = true;
                    view->drawer_pressed = WD_NONE;
                    view->show_peek = false;
                    view->show_finish_toast = false;
                    nav->drawer_dirty = true;
                    nav->gesture_consumed = true;
                    nav->suppress_tap_only = false;
                } else if ((now_us - nav->down_us) >= LONG_PRESS_US &&
                           nav->max_travel_px <= TAP_MAX_TRAVEL_PX) {
                    // Stationary long press -> opens Control & App Switcher Drawer!
                    view->drawer_open = true;
                    view->drawer_pressed = WD_NONE;
                    view->show_peek = false;
                    view->show_finish_toast = false;
                    nav->drawer_dirty = true;
                    nav->gesture_consumed = true;
                    nav->suppress_tap_only = false;
                }
            }
        }
    } else if (nav->touching && (now_us - nav->last_seen_us) >= TOUCH_RELEASE_US) {
        // Finger genuinely lifted past debounce window
        nav->touching = false;
        int dx = nav->last_x - nav->x0;
        int dy = nav->last_y - nav->y0;
        int64_t dur_us = nav->last_seen_us - nav->down_us;

        if (view->drawer_open && !nav->gesture_consumed) {
            watch_drawer_btn_t hit = watch_drawer_hit(nav->last_x, nav->last_y);
            view->drawer_pressed = WD_NONE;
            nav->drawer_dirty = true;
            if (hit == WD_NONE) {
                view->drawer_open = false;
            } else if (hit >= WD_FIN_GOLD && hit <= WD_FIN_DARK) {
                view->finish = (watch_finish_t)(hit - WD_FIN_GOLD);
                act = WNAV_ACT_PREFS_CHANGED;
            } else if (hit >= WD_IDLE_FULL && hit <= WD_IDLE_OFF) {
                view->idle_mode = (watch_idle_mode_t)(hit - WD_IDLE_FULL);
                act = WNAV_ACT_PREFS_CHANGED;
            } else if (hit == WD_ACT_SYNC) {
                act = WNAV_ACT_SYNC_NTP;
            } else if (hit == WD_ACT_SLEEP) {
                act = WNAV_ACT_SLEEP_NOW;
            } else if (hit == WD_OTA_HEX) {
                act = WNAV_ACT_SWITCH_SLOT_0;
            } else if (hit == WD_OTA_PLAY) {
                act = WNAV_ACT_SWITCH_SLOT_1;
            } else if (hit == WD_OTA_GEMINI) {
                act = WNAV_ACT_SWITCH_SLOT_2;
            } else if (hit == WD_OTA_MUSE) {
                act = WNAV_ACT_SWITCH_SLOT_3;
            }
        } else if (!nav->gesture_consumed) {
            if (dy <= -SWIPE_FLICK_Y_PX && abs(dy) > (int)(abs(dx) * 1.2f)) {
                view->drawer_open = true;
                view->drawer_pressed = WD_NONE;
                view->show_peek = false;
                view->show_finish_toast = false;
                nav->drawer_dirty = true;
            } else if (abs(dx) >= SWIPE_FLICK_X_PX && abs(dx) > (int)(abs(dy) * 1.2f)) {
                int dir = (dx < 0) ? 1 : (WATCH_FINISH_COUNT - 1);
                view->finish = (watch_finish_t)((view->finish + dir) % WATCH_FINISH_COUNT);
                view->show_peek = false;
                view->show_finish_toast = true;
                nav->toast_until_us = now_us + TOAST_DUR_US;
                act = WNAV_ACT_PREFS_CHANGED;
            } else if (!nav->suppress_tap_only &&
                       nav->max_travel_px <= TAP_MAX_TRAVEL_PX &&
                       dur_us <= TAP_MAX_DUR_US) {
                // Strictly stationary quick tap -> toggle Date + Battery micro-peek!
                view->show_finish_toast = false;
                if (view->show_peek) {
                    view->show_peek = false;
                } else {
                    view->show_peek = true;
                    nav->peek_until_us = now_us + PEEK_DUR_US;
                    act = WNAV_ACT_REFRESH_BATTERY;
                }
            }
        }
        nav->suppress_tap_only = false;
        nav->last_activity_us = now_us;
    }

    // Expire fleeting peek & finish toast
    if (view->show_peek && now_us > nav->peek_until_us) {
        view->show_peek = false;
    }
    if (view->show_finish_toast && now_us > nav->toast_until_us) {
        view->show_finish_toast = false;
    }
    return act;
}

bool watch_nav_should_sleep(const watch_nav_t *nav, const watch_view_t *view,
                            bool boot_dn, bool pwr_dn, int64_t now_us,
                            int64_t awake_timeout_us) {
    if (nav->touching || boot_dn || pwr_dn || nav->chord_seen) return false;
    int64_t limit = view->drawer_open ? (awake_timeout_us * 2) : awake_timeout_us;
    return (now_us - nav->last_activity_us) >= limit;
}
