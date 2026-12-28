#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "watch_dial.h"
#include "watch_nav.h"

static watch_nav_t nav;
static watch_view_t view;
static int64_t t_us = 1000000LL;

static void reset_env(void) {
    memset(&view, 0, sizeof(view));
    view.finish = WATCH_FINISH_GOLD;
    view.idle_mode = WATCH_IDLE_AOD_ECO;
    view.awake = true;
    view.drawer_pressed = WD_NONE;
    t_us = 1000000LL;
    watch_nav_init(&nav, t_us);
}

static watch_nav_action_t step(int dt_ms, bool boot, bool pwr, bool touch, int tx, int ty) {
    t_us += (int64_t)dt_ms * 1000LL;
    return watch_nav_step(&nav, &view, boot, pwr, touch, tx, ty, t_us);
}

static void test_both_buttons_staggered_release(void) {
    printf("1. Both buttons pressed & released staggered (20ms apart) -> drawer opens ONCE and STAYS open\n");
    reset_env();
    assert(!view.drawer_open);
    // Press BOOT, then PWR 20ms later, hold both 120ms, release BOOT first, release PWR 30ms later
    assert(step(20, true,  false, false, 0, 0) == WNAV_ACT_NONE);
    assert(step(20, true,  true,  false, 0, 0) == WNAV_ACT_NONE);
    assert(step(80, true,  true,  false, 0, 0) == WNAV_ACT_NONE);
    assert(step(30, false, true,  false, 0, 0) == WNAV_ACT_NONE);
    assert(!view.drawer_open); // Not yet until both released
    assert(step(30, false, false, false, 0, 0) == WNAV_ACT_NONE);
    assert(view.drawer_open);  // Opened ONCE!
    // Wait 200ms idle -> MUST STAY OPEN!
    for (int i = 0; i < 10; i++) assert(step(20, false, false, false, 0, 0) == WNAV_ACT_NONE);
    assert(view.drawer_open);

    // Now test reverse stagger (release PWR first, then BOOT 40ms later) -> closes ONCE!
    assert(step(20, true,  true,  false, 0, 0) == WNAV_ACT_NONE);
    assert(step(80, true,  true,  false, 0, 0) == WNAV_ACT_NONE);
    assert(step(40, true,  false, false, 0, 0) == WNAV_ACT_NONE);
    assert(step(20, false, false, false, 0, 0) == WNAV_ACT_NONE);
    assert(!view.drawer_open);
}

static void test_both_buttons_long_hold_switches_ota(void) {
    printf("2. Both buttons held >= 280ms -> switches to next OTA app\n");
    reset_env();
    watch_nav_action_t got = WNAV_ACT_NONE;
    for (int i = 0; i < 12; i++) {
        watch_nav_action_t a = step(30, true, true, false, 0, 0);
        if (a != WNAV_ACT_NONE) got = a;
    }
    assert(got == WNAV_ACT_SWITCH_NEXT_APP);
}

static void test_wake_with_boot_button_stays_open(void) {
    printf("3. Wake from Light Sleep via BOOT button -> drawer opens & stays open when BOOT released\n");
    reset_env();
    watch_nav_on_wake(&nav, &view, 2 /*NAV_WAKE_BOOT*/, true, false, t_us);
    assert(view.drawer_open);
    // Finger still holds BOOT for 80ms after wake, then releases!
    assert(step(40, true,  false, false, 0, 0) == WNAV_ACT_NONE);
    assert(step(40, true,  false, false, 0, 0) == WNAV_ACT_NONE);
    assert(step(30, false, false, false, 0, 0) == WNAV_ACT_NONE);
    assert(view.drawer_open); // MUST STILL BE OPEN! (Previous bug closed it here!)
    // Next deliberate BOOT press closes it cleanly
    assert(step(30, true,  false, false, 0, 0) == WNAV_ACT_NONE);
    assert(step(30, false, false, false, 0, 0) == WNAV_ACT_NONE);
    assert(!view.drawer_open);
}

static void test_swipe_left_right_with_i2c_glitch_and_curve(void) {
    printf("4. Curved horizontal swipes with 30ms I2C dropout glitch -> reliable finish cycle, NO date peek\n");
    reset_env();
    assert(view.finish == WATCH_FINISH_GOLD);

    // Swipe LEFT with a natural thumb arc (dy=+25) AND a 1-frame (30ms) I2C dropout mid-swipe!
    assert(step(20, false, false, true,  320, 230) == WNAV_ACT_NONE);
    assert(step(20, false, false, true,  295, 238) == WNAV_ACT_NONE);
    assert(step(30, false, false, false,   0,   0) == WNAV_ACT_NONE); // 30ms I2C glitch!
    assert(!view.show_peek);                                          // MUST NOT fire date peek!
    assert(step(20, false, false, true,  265, 248) == WNAV_ACT_PREFS_CHANGED);
    assert(view.finish == WATCH_FINISH_PLATINUM);
    assert(view.show_finish_toast);
    assert(!view.show_peek);

    // Continue dragging further left during same swipe -> must NOT double-cycle!
    assert(step(20, false, false, true,  180, 255) == WNAV_ACT_NONE);
    assert(step(20, false, false, true,  120, 260) == WNAV_ACT_NONE);
    assert(view.finish == WATCH_FINISH_PLATINUM);

    // Release cleanly (wait >65ms)
    for (int i = 0; i < 4; i++) assert(step(25, false, false, false, 0, 0) == WNAV_ACT_NONE);
    assert(!view.show_peek);

    // Back-to-back quick flick RIGHT (32px) -> returns to GOLD
    assert(step(20, false, false, true,  180, 230) == WNAV_ACT_NONE);
    assert(step(20, false, false, true,  214, 236) == WNAV_ACT_NONE);
    assert(step(30, false, false, false,   0,   0) == WNAV_ACT_NONE);
    assert(step(40, false, false, false,   0,   0) == WNAV_ACT_PREFS_CHANGED);
    assert(view.finish == WATCH_FINISH_GOLD);
    assert(!view.show_peek);
}

static void test_stationary_tap_vs_sloppy_drag(void) {
    printf("5. Stationary quick tap toggles Date Peek; 25px sloppy drag does NOT trigger Date Peek\n");
    reset_env();
    assert(!view.show_peek);
    // Clean quick tap (100ms, 4px jitter)
    assert(step(20, false, false, true,  230, 230) == WNAV_ACT_NONE);
    assert(step(60, false, false, true,  234, 228) == WNAV_ACT_NONE);
    assert(step(80, false, false, false,   0,   0) == WNAV_ACT_REFRESH_BATTERY);
    assert(view.show_peek);

    // Second clean tap closes Date Peek
    assert(step(20, false, false, true,  230, 230) == WNAV_ACT_NONE);
    assert(step(40, false, false, true,  231, 230) == WNAV_ACT_NONE);
    assert(step(80, false, false, false,   0,   0) == WNAV_ACT_NONE);
    assert(!view.show_peek);

    // Sloppy aborted 24px micro-drag (neither swipe nor tap) -> does NOT pop Date Peek
    assert(step(20, false, false, true,  200, 200) == WNAV_ACT_NONE);
    assert(step(30, false, false, true,  224, 215) == WNAV_ACT_NONE);
    assert(step(80, false, false, false,   0,   0) == WNAV_ACT_NONE);
    assert(!view.show_peek);
}

static void test_wake_touch_tap_vs_swipe(void) {
    printf("6. Wake via Touch: stationary wake-tap does NOT pop date; swipe off wake STILL works!\n");
    reset_env();
    watch_nav_on_wake(&nav, &view, 1 /*NAV_WAKE_TOUCH*/, false, false, t_us);
    // Stationary wake tap
    assert(step(20, false, false, true,  230, 230) == WNAV_ACT_NONE);
    assert(step(40, false, false, true,  232, 231) == WNAV_ACT_NONE);
    assert(step(80, false, false, false,   0,   0) == WNAV_ACT_NONE);
    assert(!view.show_peek);

    // Wake via swipe LEFT -> immediately cycles finish!
    watch_nav_on_wake(&nav, &view, 1 /*NAV_WAKE_TOUCH*/, false, false, t_us);
    assert(step(20, false, false, true,  300, 230) == WNAV_ACT_NONE);
    assert(step(20, false, false, true,  240, 234) == WNAV_ACT_PREFS_CHANGED);
    assert(view.finish == WATCH_FINISH_PLATINUM);
}

static void test_drawer_swipe_up_and_swipe_down_and_buttons(void) {
    printf("7. Swipe UP opens drawer; tap SLATE selects finish; swipe DOWN closes drawer\n");
    reset_env();
    assert(step(20, false, false, true,  233, 320) == WNAV_ACT_NONE);
    assert(step(20, false, false, true,  236, 250) == WNAV_ACT_NONE);
    assert(view.drawer_open);
    for (int i = 0; i < 4; i++) assert(step(25, false, false, false, 0, 0) == WNAV_ACT_NONE);

    // Tap SLATE pill (x=350, y=120)
    assert(step(20, false, false, true,  350, 120) == WNAV_ACT_NONE);
    assert(view.drawer_pressed == WD_FIN_DARK);
    assert(step(80, false, false, false,   0,   0) == WNAV_ACT_PREFS_CHANGED);
    assert(view.finish == WATCH_FINISH_STEALTH);
    assert(view.drawer_open); // Stays open for further tweaks

    // Swipe DOWN closes drawer cleanly!
    assert(step(20, false, false, true,  233, 180) == WNAV_ACT_NONE);
    assert(step(20, false, false, true,  230, 260) == WNAV_ACT_NONE);
    assert(!view.drawer_open);
    for (int i = 0; i < 4; i++) assert(step(25, false, false, false, 0, 0) == WNAV_ACT_NONE);

    // Short PWR press when drawer is closed -> SLEEP NOW
    assert(step(20, false, true,  false, 0, 0) == WNAV_ACT_NONE);
    assert(step(20, false, false, false, 0, 0) == WNAV_ACT_SLEEP_NOW);
}

int main(void) {
    test_both_buttons_staggered_release();
    test_both_buttons_long_hold_switches_ota();
    test_wake_with_boot_button_stays_open();
    test_swipe_left_right_with_i2c_glitch_and_curve();
    test_stationary_tap_vs_sloppy_drag();
    test_wake_touch_tap_vs_swipe();
    test_drawer_swipe_up_and_swipe_down_and_buttons();
    printf("\nALL 7 MOVADO NAVIGATION & GESTURE SCENARIO TESTS PASSED!\n");
    return 0;
}
