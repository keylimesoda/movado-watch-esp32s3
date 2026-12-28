#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "watch_dial.h"

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static void write_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len) {
    uint8_t hdr[8];
    write_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len > 0) fwrite(data, 1, len, f);
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, (const Bytef *)type, 4);
    if (len > 0) crc = crc32(crc, data, len);
    uint8_t crc_b[4];
    write_be32(crc_b, (uint32_t)crc);
    fwrite(crc_b, 1, 4, f);
}

static void save_png(const char *path, const uint16_t *fb) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = {0};
    write_be32(ihdr + 0, WATCH_W);
    write_be32(ihdr + 4, WATCH_H);
    ihdr[8] = 8;
    ihdr[9] = 2;
    write_chunk(f, "IHDR", ihdr, 13);

    size_t raw_len = (size_t)WATCH_H * (1 + WATCH_W * 3);
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    assert(raw != NULL);
    for (int y = 0; y < WATCH_H; y++) {
        uint8_t *row = raw + (size_t)y * (1 + WATCH_W * 3);
        row[0] = 0;
        for (int x = 0; x < WATCH_W; x++) {
            // Circular bezel clip for authentic round AMOLED preview
            int dx = x - WATCH_CX, dy = y - WATCH_CY;
            if (dx * dx + dy * dy > WATCH_R * WATCH_R) {
                row[1 + x * 3 + 0] = 16;
                row[1 + x * 3 + 1] = 16;
                row[1 + x * 3 + 2] = 18;
                continue;
            }
            uint16_t sw = fb[y * WATCH_W + x];
            uint16_t c = (uint16_t)((sw >> 8) | (sw << 8));
            row[1 + x * 3 + 0] = (uint8_t)(((c >> 11) & 31) * 255 / 31);
            row[1 + x * 3 + 1] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            row[1 + x * 3 + 2] = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    uLong comp_len = compressBound((uLong)raw_len);
    uint8_t *comp = (uint8_t *)malloc(comp_len);
    assert(compress2(comp, &comp_len, raw, (uLong)raw_len, 6) == Z_OK);
    write_chunk(f, "IDAT", comp, (uint32_t)comp_len);
    write_chunk(f, "IEND", NULL, 0);
    free(comp);
    free(raw);
    fclose(f);
}

static void report_oled_fill(const char *label, const uint16_t *fb) {
    int lit = 0, total = 0;
    for (int y = 0; y < WATCH_H; y++) {
        for (int x = 0; x < WATCH_W; x++) {
            int dx = x - WATCH_CX, dy = y - WATCH_CY;
            if (dx * dx + dy * dy <= WATCH_R * WATCH_R) {
                total++;
                if (fb[y * WATCH_W + x] != 0) lit++;
            }
        }
    }
    printf("  %-26s: %5d / %d lit pixels (%.2f%% OLED active!)\n",
           label, lit, total, 100.0 * (double)lit / (double)total);
}

int main(void) {
    static uint16_t fb[WATCH_W * WATCH_H];

    // Classic watchmaker's 10:10:32 photography pose!
    watch_view_t v = {
        .hour = 10, .min = 10, .sec = 32, .subsec = 0.4f,
        .wday = 0, .mday = 27, .month = 12, .time_valid = true,
        .finish = WATCH_FINISH_GOLD,
        .idle_mode = WATCH_IDLE_AOD_ECO,
        .awake = true,
        .eco_8col_active = false,
        .show_peek = false,
        .drawer_open = false,
        .drawer_pressed = -1,
        .light_x = -0.45f, .light_y = -0.35f,
        .battery_pct = 86.0f, .usb_in = false,
        .slot_valid = {true, true, true, true},
    };

    watch_dial_render(&v, fb);
    report_oled_fill("01 Gold Classic (Awake)", fb);
    save_png("tests/out/01_gold_awake.png", fb);

    v.finish = WATCH_FINISH_PLATINUM;
    v.show_peek = false;
    watch_dial_render(&v, fb);
    report_oled_fill("02 Platinum 950 (Awake)", fb);
    save_png("tests/out/02_platinum_peek.png", fb);

    v.finish = WATCH_FINISH_ROSE;
    v.show_peek = false;
    watch_dial_render(&v, fb);
    report_oled_fill("05 Rose Gold (Awake)", fb);
    save_png("tests/out/05_rose_gold.png", fb);

    v.finish = WATCH_FINISH_STEALTH;
    watch_dial_render(&v, fb);
    report_oled_fill("06 Stealth Gunmetal", fb);
    save_png("tests/out/06_stealth.png", fb);

    v.finish = WATCH_FINISH_GOLD;
    v.awake = false;
    v.show_peek = false;
    v.eco_8col_active = true;
    watch_dial_render(&v, fb);
    report_oled_fill("03 Gold Eco 8-Color AOD", fb);
    save_png("tests/out/03_gold_eco8.png", fb);

    v.finish = WATCH_FINISH_GOLD;
    v.awake = true;
    v.eco_8col_active = false;
    v.drawer_open = true;
    watch_dial_render(&v, fb);
    save_png("tests/out/04_control_drawer.png", fb);

    printf("Rendered all 6 Movado preview PNGs!\n");
    return 0;
}
