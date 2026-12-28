#include "watch_dial.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// RGB565 Swapped (CO5300 Big-Endian) Helpers & Clean Micro-Font
// ============================================================================

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint16_t rgb565_sw(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((c >> 8) | (c << 8));
}

static inline uint16_t blend565_sw(uint16_t dst_sw, uint8_t sr, uint8_t sg, uint8_t sb, float a) {
    if (a <= 0.004f) return dst_sw;
    if (a >= 0.996f) return rgb565_sw(sr, sg, sb);
    uint32_t alpha = (uint32_t)(a * 256.0f + 0.5f);
    if (alpha > 256) alpha = 256;
    uint32_t inv = 256 - alpha;
    uint16_t d = (uint16_t)((dst_sw >> 8) | (dst_sw << 8));
    uint32_t dr = ((d >> 11) & 31) * 255 / 31;
    uint32_t dg = ((d >> 5) & 63) * 255 / 63;
    uint32_t db = (d & 31) * 255 / 31;
    uint8_t rr = (uint8_t)((dr * inv + (uint32_t)sr * alpha) >> 8);
    uint8_t gg = (uint8_t)((dg * inv + (uint32_t)sg * alpha) >> 8);
    uint8_t bb = (uint8_t)((db * inv + (uint32_t)sb * alpha) >> 8);
    return rgb565_sw(rr, gg, bb);
}

// Compact crisp 5x7 uppercase/digit font for micro-signature, peek & drawer
typedef struct { char ch; uint8_t r[7]; } glyph5x7_t;
static const glyph5x7_t kFont[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    {':', {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}},
    {'%', {0x19,0x19,0x02,0x04,0x08,0x13,0x13}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'/', {0x01,0x02,0x04,0x04,0x08,0x10,0x00}},
    {'>', {0x10,0x08,0x04,0x02,0x04,0x08,0x10}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
};

static const uint8_t *find_glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    for (size_t i = 0; i < sizeof(kFont) / sizeof(kFont[0]); i++) {
        if (kFont[i].ch == c) return kFont[i].r;
    }
    return kFont[0].r;
}

static void draw_text_spaced(uint16_t *fb, int cx, int y, const char *s, int scale, int extra_track, uint16_t col) {
    int n = (int)strlen(s);
    if (n <= 0) return;
    int adv = 6 * scale + extra_track;
    int total_w = n * adv - (scale + extra_track);
    int x0 = cx - total_w / 2;
    for (int i = 0; i < n; i++) {
        const uint8_t *g = find_glyph(s[i]);
        for (int row = 0; row < 7; row++) {
            uint8_t bits = g[row];
            for (int bit = 0; bit < 5; bit++) {
                if (!(bits & (1u << (4 - bit)))) continue;
                int px0 = x0 + i * adv + bit * scale;
                int py0 = y + row * scale;
                for (int dy = 0; dy < scale; dy++) {
                    int py = py0 + dy;
                    if ((unsigned)py >= WATCH_H) continue;
                    for (int dx = 0; dx < scale; dx++) {
                        int px = px0 + dx;
                        if ((unsigned)px < WATCH_W) fb[py * WATCH_W + px] = col;
                    }
                }
            }
        }
    }
}

// Ultra-fast integer rounded rectangle (zero per-pixel sqrtf -> <0.3ms for whole drawer!)
static void fill_round_rect_fast(uint16_t *fb, int x, int y, int w, int h, int rad, uint16_t col) {
    if (rad > w / 2) rad = w / 2;
    if (rad > h / 2) rad = h / 2;
    int r2 = rad * rad;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if ((unsigned)py >= WATCH_H) continue;
        int inset = 0;
        if (j < rad) {
            int dy = rad - 1 - j;
            int dx = 0;
            while (dx < rad && dx * dx + dy * dy <= r2) dx++;
            inset = rad - dx;
        } else if (j >= h - rad) {
            int dy = j - (h - rad);
            int dx = 0;
            while (dx < rad && dx * dx + dy * dy <= r2) dx++;
            inset = rad - dx;
        }
        int x0 = x + inset;
        int x1 = x + w - inset;
        if (x0 < 0) x0 = 0;
        if (x1 > WATCH_W) x1 = WATCH_W;
        uint16_t *row = fb + py * WATCH_W;
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

// ============================================================================
// Collector Metallic Finish Palettes (Museum Swiss Horology)
// ============================================================================

typedef struct {
    const char *name;
    // Bright polished facet / specular highlight
    float hi_r, hi_g, hi_b;
    // Mid brushed satin tone
    float mid_r, mid_g, mid_b;
    // Deep bevel shadow facet
    float sh_r, sh_g, sh_b;
    // Subtle signature & accent tone
    uint8_t sig_r, sig_g, sig_b;
    // 1-bit-calibrated Eco 8-Color RGB (channels strictly 0 or 255 for CO5300 0x39!)
    uint8_t eco_r, eco_g, eco_b;
} metal_pal_t;

static const metal_pal_t kMetals[WATCH_FINISH_COUNT] = {
    [WATCH_FINISH_GOLD] = {
        .name = "18K GOLD",
        .hi_r  = 255.0f, .hi_g  = 236.0f, .hi_b  = 158.0f,
        .mid_r = 216.0f, .mid_g = 176.0f, .mid_b =  78.0f,
        .sh_r  = 118.0f, .sh_g  =  86.0f, .sh_b  =  30.0f,
        .sig_r = 128, .sig_g = 104, .sig_b = 52,
        .eco_r = 255, .eco_g = 255, .eco_b = 0,     // Pure gold/yellow in 8-color mode
    },
    [WATCH_FINISH_PLATINUM] = {
        .name = "PLATINUM",
        .hi_r  = 252.0f, .hi_g  = 254.0f, .hi_b  = 255.0f,
        .mid_r = 192.0f, .mid_g = 198.0f, .mid_b = 208.0f,
        .sh_r  =  94.0f, .sh_g  = 100.0f, .sh_b  = 112.0f,
        .sig_r = 114, .sig_g = 118, .sig_b = 126,
        .eco_r = 255, .eco_g = 255, .eco_b = 255,   // Pure crisp silver-white in 8-color mode
    },
    [WATCH_FINISH_ROSE] = {
        .name = "ROSE GOLD",
        .hi_r  = 255.0f, .hi_g  = 222.0f, .hi_b  = 196.0f,
        .mid_r = 216.0f, .mid_g = 148.0f, .mid_b = 118.0f,
        .sh_r  = 118.0f, .sh_g  =  70.0f, .sh_b  =  54.0f,
        .sig_r = 132, .sig_g = 90, .sig_b = 74,
        .eco_r = 255, .eco_g = 255, .eco_b = 0,     // Warm gold in 8-color mode
    },
    [WATCH_FINISH_STEALTH] = {
        .name = "STEALTH GRANITE",
        .hi_r  =  96.0f, .hi_g  = 100.0f, .hi_b  = 110.0f,
        .mid_r =  36.0f, .mid_g =  39.0f, .mid_b =  46.0f,
        .sh_r  =  13.0f, .sh_g  =  14.0f, .sh_b  =  18.0f,
        .sig_r = 148, .sig_g = 154, .sig_b = 164,
        .eco_r =   0, .eco_g = 255, .eco_b = 255,   // Cool luminous cyan-silver in 8-color mode
    },
};

// Curved bottom-rim horological signature renderer ("SWISS   MOVADO   MADE")
// Renders anti-aliased (2x2 supersampled) glyphs tangent to a circular arc at radius `r_arc`
// `center_deg = 0` is 6 o'clock; negative = left toward 7 o'clock; positive = right toward 5 o'clock.
static void draw_curved_bottom_text(uint16_t *fb, float cx, float cy, float r_arc,
                                    float center_deg, float step_deg, float scale,
                                    const char *s, uint8_t cr, uint8_t cg, uint8_t cb) {
    int n = (int)strlen(s);
    if (n <= 0) return;
    float start_deg = center_deg - 0.5f * (float)(n - 1) * step_deg;
    const float gw = 5.0f * scale;
    const float gh = 7.0f * scale;
    const float half_gw = gw * 0.5f;
    const float half_gh = gh * 0.5f;
    const float inv_scale = 1.0f / scale;

    for (int i = 0; i < n; i++) {
        if (s[i] == ' ') continue;
        const uint8_t *g = find_glyph(s[i]);
        float deg = start_deg + (float)i * step_deg;
        float th = deg * ((float)M_PI / 180.0f);
        float st = sinf(th), ct = cosf(th);
        // Glyph center on bottom arc (6 o'clock = +Y)
        float gcx = cx + r_arc * st;
        float gcy = cy + r_arc * ct;
        // Tangent vector (left-to-right along bottom rim) & outward radial ("down")
        float tx = ct, ty = -st;
        float rx = st, ry =  ct;

        int pad = (int)ceilf(sqrtf(half_gw * half_gw + half_gh * half_gh)) + 2;
        int x0 = (int)floorf(gcx) - pad, x1 = (int)ceilf(gcx) + pad;
        int y0 = (int)floorf(gcy) - pad, y1 = (int)ceilf(gcy) + pad;
        if (x0 < 0) x0 = 0;
        if (x1 >= WATCH_W) x1 = WATCH_W - 1;
        if (y0 < 0) y0 = 0;
        if (y1 >= WATCH_H) y1 = WATCH_H - 1;

        for (int py = y0; py <= y1; py++) {
            uint16_t *row = fb + py * WATCH_W;
            for (int px = x0; px <= x1; px++) {
                // 2x2 sub-pixel supersampling for watchmaker-crisp curved letters
                int hits = 0;
                for (int sy = 0; sy < 2; sy++) {
                    float ddy = ((float)py + (sy ? 0.25f : -0.25f)) - gcy;
                    for (int sx = 0; sx < 2; sx++) {
                        float ddx = ((float)px + (sx ? 0.25f : -0.25f)) - gcx;
                        float u = (ddx * tx + ddy * ty + half_gw) * inv_scale;
                        float v = (ddx * rx + ddy * ry + half_gh) * inv_scale;
                        int iu = (int)floorf(u);
                        int iv = (int)floorf(v);
                        if ((unsigned)iu < 5u && (unsigned)iv < 7u) {
                            if (g[iv] & (1u << (4 - iu))) hits++;
                        }
                    }
                }
                if (hits > 0) {
                    row[px] = blend565_sw(row[px], cr, cg, cb, (float)hits * 0.25f);
                }
            }
        }
    }
}

// ============================================================================
// 1. Iconic 12 o'clock Concave Spun-Metal Museum Sun Dot
// ============================================================================

// Cached 48x48 Museum Sun Dot sprite (re-shaded only when finish/IMU light changes -> 35+ FPS!)
#define SUN_SPR_SZ 48
static uint16_t s_sun_spr[SUN_SPR_SZ * SUN_SPR_SZ];
static bool     s_sun_valid = false;
static int      s_sun_fin = -1;
static float    s_sun_lx = 99.0f, s_sun_ly = 99.0f, s_sun_dim = -1.0f;

static void draw_museum_sun_dot(uint16_t *fb, float cx, float cy, float rad,
                                const metal_pal_t *p, int fin_id, float lx, float ly,
                                bool eco_8col, float dim) {
    if (eco_8col) {
        // Pure solid 1-bit-calibrated Museum Sun Disc (crisp & iconic in CO5300 0x39!)
        uint16_t ec = rgb565_sw(p->eco_r, p->eco_g, p->eco_b);
        int x0 = (int)floorf(cx - rad), x1 = (int)ceilf(cx + rad);
        int y0 = (int)floorf(cy - rad), y1 = (int)ceilf(cy + rad);
        float r2 = rad * rad;
        for (int y = y0; y <= y1; y++) {
            if ((unsigned)y >= WATCH_H) continue;
            uint16_t *row = fb + y * WATCH_W;
            float dy = (float)y - cy;
            for (int x = x0; x <= x1; x++) {
                if ((unsigned)x >= WATCH_W) continue;
                float dx = (float)x - cx;
                if (dx * dx + dy * dy <= r2) row[x] = ec;
            }
        }
        return;
    }

    if (!s_sun_valid || s_sun_fin != fin_id || fabsf(s_sun_dim - dim) > 0.01f ||
        fabsf(s_sun_lx - lx) > 0.025f || fabsf(s_sun_ly - ly) > 0.025f) {
        s_sun_valid = true;
        s_sun_fin = fin_id;
        s_sun_lx = lx;
        s_sun_ly = ly;
        s_sun_dim = dim;

        float llen = sqrtf(lx * lx + ly * ly + 1.0f);
        float ldx = lx / llen, ldy = ly / llen, ldz = 1.0f / llen;
        float light_ang = atan2f(ly, lx) + 0.6f;
        float half = (float)SUN_SPR_SZ * 0.5f;

        for (int j = 0; j < SUN_SPR_SZ; j++) {
            float dy = (float)j - half + 0.5f;
            for (int i = 0; i < SUN_SPR_SZ; i++) {
                float dx = (float)i - half + 0.5f;
                float d = sqrtf(dx * dx + dy * dy);
                float cov = clampf(rad - d + 0.5f, 0.0f, 1.0f);
                if (cov <= 0.0f) {
                    s_sun_spr[j * SUN_SPR_SZ + i] = 0;
                    continue;
                }
                float u = clampf(d / rad, 0.0f, 1.0f);
                float nx = -dx / rad * 0.62f;
                float ny = -dy / rad * 0.62f;
                float nz = sqrtf(fmaxf(0.1f, 1.0f - nx * nx - ny * ny));
                float groove = 0.055f * sinf(d * 2.65f);
                float ang = atan2f(dy, dx);
                float aniso = 0.14f * cosf(2.0f * (ang - light_ang)) * (0.25f + 0.75f * u);
                float ndl = clampf(nx * ldx + ny * ldy + nz * ldz, 0.0f, 1.0f);
                float hx = ldx, hy = ldy, hz = ldz + 1.0f;
                float hlen = sqrtf(hx * hx + hy * hy + hz * hz);
                float ndh = clampf((nx * hx + ny * hy + nz * hz) / hlen, 0.0f, 1.0f);
                float spec = powf(ndh, 14.0f) * 0.72f;
                float rim = (u > 0.87f) ? (0.35f * (1.0f - fabsf(u - 0.94f) / 0.08f)) : 0.0f;
                if (rim < 0.0f) rim = 0.0f;

                float shade = clampf(0.18f + 0.78f * ndl + aniso + groove + rim, 0.0f, 1.0f);
                float rr, gg, bb;
                if (shade < 0.5f) {
                    float t = shade * 2.0f;
                    rr = p->sh_r + (p->mid_r - p->sh_r) * t;
                    gg = p->sh_g + (p->mid_g - p->sh_g) * t;
                    bb = p->sh_b + (p->mid_b - p->sh_b) * t;
                } else {
                    float t = (shade - 0.5f) * 2.0f;
                    rr = p->mid_r + (p->hi_r - p->mid_r) * t;
                    gg = p->mid_g + (p->hi_g - p->mid_g) * t;
                    bb = p->mid_b + (p->hi_b - p->mid_b) * t;
                }
                // Scale specular gleam proportionally to finish brightness so Dark Granite stays stealthy!
                float spec_k = p->hi_r / 255.0f;
                float spec_boost = (fin_id == WATCH_FINISH_STEALTH)
                                       ? (spec * 32.0f)
                                       : (spec * 115.0f * spec_k);
                // On Stealth Granite, preserve a dark obsidian interior + crisp directional upper rim glint
                if (fin_id == WATCH_FINISH_STEALTH) {
                    rr *= 0.78f; gg *= 0.78f; bb *= 0.80f;
                    if (u > 0.84f) {
                        float rim_arc = clampf(0.55f - 0.65f * (dx * ldx + dy * ldy) / rad, 0.08f, 1.0f);
                        float rim_w = 1.0f - fabsf(u - 0.93f) / 0.10f;
                        if (rim_w > 0.0f) {
                            rr += rim_w * rim_arc * 68.0f;
                            gg += rim_w * rim_arc * 72.0f;
                            bb += rim_w * rim_arc * 80.0f;
                        }
                    }
                }
                rr = clampf((rr + spec_boost) * dim * cov, 0.0f, 255.0f);
                gg = clampf((gg + spec_boost * 0.96f) * dim * cov, 0.0f, 255.0f);
                bb = clampf((bb + spec_boost * 0.90f) * dim * cov, 0.0f, 255.0f);
                s_sun_spr[j * SUN_SPR_SZ + i] = rgb565_sw((uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
            }
        }
    }

    int ox = (int)(cx - (float)SUN_SPR_SZ * 0.5f);
    int oy = (int)(cy - (float)SUN_SPR_SZ * 0.5f);
    for (int j = 0; j < SUN_SPR_SZ; j++) {
        int py = oy + j;
        if ((unsigned)py >= WATCH_H) continue;
        uint16_t *dst = fb + py * WATCH_W;
        const uint16_t *src = s_sun_spr + j * SUN_SPR_SZ;
        for (int i = 0; i < SUN_SPR_SZ; i++) {
            int px = ox + i;
            if ((unsigned)px < WATCH_W && src[i] != 0) dst[px] = src[i];
        }
    }
}

// ============================================================================
// 2. Sculpted Faceted Dauphine Hand (Exact Analytical Sub-Pixel AA!)
// ============================================================================

// Evaluates exact half-width of a tapered Dauphine blade along its axis `s`
// s in [-tail .. +len]; widest at s = 0 (pivot), tapering linearly to sharp tip & tail!
static void draw_dauphine_hand(uint16_t *fb, float cx, float cy, float angle_rad,
                               float len, float tail, float half_w,
                               const metal_pal_t *p, float lx, float ly,
                               bool eco_8col, float dim) {
    // Hand forward unit vector: angle 0 = 12 o'clock (0, -1), clockwise positive!
    float fx = sinf(angle_rad);
    float fy = -cosf(angle_rad);
    // Right perpendicular unit vector
    float rx = cosf(angle_rad);
    float ry = sinf(angle_rad);

    // Tight bounding box around the 4 diamond vertices
    float vx[4] = {
        cx + fx * len,
        cx - fx * tail,
        cx + rx * half_w,
        cx - rx * half_w,
    };
    float vy[4] = {
        cy + fy * len,
        cy - fy * tail,
        cy + ry * half_w,
        cy - ry * half_w,
    };
    float minxf = vx[0], maxxf = vx[0], minyf = vy[0], maxyf = vy[0];
    for (int i = 1; i < 4; i++) {
        if (vx[i] < minxf) minxf = vx[i];
        if (vx[i] > maxxf) maxxf = vx[i];
        if (vy[i] < minyf) minyf = vy[i];
        if (vy[i] > maxyf) maxyf = vy[i];
    }
    int x0 = (int)floorf(minxf - 2.0f);
    int x1 = (int)ceilf(maxxf + 2.0f);
    int y0 = (int)floorf(minyf - 2.0f);
    int y1 = (int)ceilf(maxyf + 2.0f);
    if (x0 < 0) x0 = 0;
    if (x1 >= WATCH_W) x1 = WATCH_W - 1;
    if (y0 < 0) y0 = 0;
    if (y1 >= WATCH_H) y1 = WATCH_H - 1;

    // Precompute exact facet shading (left bevel vs right bevel catches skylight differently!)
    float tilt_dot = rx * lx + ry * ly; // >0 means right facet faces light
    float left_shade  = clampf(0.84f - tilt_dot * 0.28f, 0.30f, 1.00f);
    float right_shade = clampf(0.24f + tilt_dot * 0.28f, 0.14f, 0.85f);

    // Precompute slopes for true Euclidean perpendicular distance to Dauphine edges
    float inv_n_fwd  = 1.0f / sqrtf(1.0f + (half_w / len)  * (half_w / len));
    float inv_n_back = 1.0f / sqrtf(1.0f + (half_w / tail) * (half_w / tail));
    const float tip_w = 0.75f; // tiny crisp tip chamfer so the point stays luminous

    for (int y = y0; y <= y1; y++) {
        uint16_t *row = fb + y * WATCH_W;
        float dy = (float)y - cy;
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float s = dx * fx + dy * fy; // along hand [-tail .. +len]
            float w = dx * rx + dy * ry; // across hand [-half_w .. +half_w]
            float aw = fabsf(w);

            float sd;
            if (s >= 0.0f) {
                float hw_s = tip_w + (half_w - tip_w) * (1.0f - s / len);
                float d_edge = (aw - hw_s) * inv_n_fwd;
                float d_tip = s - len;
                sd = (d_edge > d_tip) ? d_edge : d_tip;
            } else {
                float hw_s = tip_w + (half_w - tip_w) * (1.0f + s / tail);
                float d_edge = (aw - hw_s) * inv_n_back;
                float d_tail = -tail - s;
                sd = (d_edge > d_tail) ? d_edge : d_tail;
            }

            if (sd >= 0.75f) continue;

            if (eco_8col) {
                // Solid crisp Dauphine silhouette for CO5300 0x39 8-color mode!
                if (sd <= 0.05f) {
                    row[x] = rgb565_sw(p->eco_r, p->eco_g, p->eco_b);
                }
                continue;
            }

            float cov = clampf(0.5f - sd, 0.0f, 1.0f);
            // Smooth 1.2px bevel blend across the center ridge (w = 0)
            float facet_t = clampf(0.5f + w * 0.75f, 0.0f, 1.0f);
            float base_shade = left_shade * (1.0f - facet_t) + right_shade * facet_t;
            // Subtle longitudinal metallic gradient along blade + razor ridge glint
            float len_grad = 0.08f * (s / len);
            float ridge_glint = (aw < 1.1f) ? (0.18f * (1.0f - aw / 1.1f)) : 0.0f;
            float sh = clampf(base_shade + len_grad + ridge_glint, 0.0f, 1.0f);

            float rr, gg, bb;
            if (sh < 0.5f) {
                float t = sh * 2.0f;
                rr = p->sh_r + (p->mid_r - p->sh_r) * t;
                gg = p->sh_g + (p->mid_g - p->sh_g) * t;
                bb = p->sh_b + (p->mid_b - p->sh_b) * t;
            } else {
                float t = (sh - 0.5f) * 2.0f;
                rr = p->mid_r + (p->hi_r - p->mid_r) * t;
                gg = p->mid_g + (p->hi_g - p->mid_g) * t;
                bb = p->mid_b + (p->hi_b - p->mid_b) * t;
            }
            rr = clampf(rr * dim, 0.0f, 255.0f);
            gg = clampf(gg * dim, 0.0f, 255.0f);
            bb = clampf(bb * dim, 0.0f, 255.0f);
            row[x] = blend565_sw(row[x], (uint8_t)rr, (uint8_t)gg, (uint8_t)bb, cov);
        }
    }
}

// ============================================================================
// 3. Whisper-Thin Sweep Second Hand (Awake Only!)
// ============================================================================

static void draw_second_hand(uint16_t *fb, float cx, float cy, float angle_rad,
                             const metal_pal_t *p) {
    float fx = sinf(angle_rad);
    float fy = -cosf(angle_rad);
    float rx = cosf(angle_rad);
    float ry = sinf(angle_rad);
    const float len = 186.0f;
    const float tail = 34.0f;

    float x_a = cx - fx * tail, y_a = cy - fy * tail;
    float x_b = cx + fx * len,  y_b = cy + fy * len;
    int x0 = (int)floorf(fminf(x_a, x_b) - 3.0f);
    int x1 = (int)ceilf(fmaxf(x_a, x_b) + 3.0f);
    int y0 = (int)floorf(fminf(y_a, y_b) - 3.0f);
    int y1 = (int)ceilf(fmaxf(y_a, y_b) + 3.0f);
    if (x0 < 0) x0 = 0;
    if (x1 >= WATCH_W) x1 = WATCH_W - 1;
    if (y0 < 0) y0 = 0;
    if (y1 >= WATCH_H) y1 = WATCH_H - 1;

    uint8_t sr = (uint8_t)clampf(p->mid_r * 0.92f, 0.0f, 255.0f);
    uint8_t sg = (uint8_t)clampf(p->mid_g * 0.92f, 0.0f, 255.0f);
    uint8_t sb = (uint8_t)clampf(p->mid_b * 0.92f, 0.0f, 255.0f);

    for (int y = y0; y <= y1; y++) {
        uint16_t *row = fb + y * WATCH_W;
        float dy = (float)y - cy;
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float s = dx * fx + dy * fy;
            if (s < -tail - 1.5f || s > len + 1.5f) continue;
            float aw = fabsf(dx * rx + dy * ry);
            float hw = (s < 0.0f) ? 1.35f : (1.15f - 0.55f * (s / len));
            float sd = aw - hw;
            if (s > len) sd = fmaxf(sd, s - len);
            if (s < -tail) sd = fmaxf(sd, -tail - s);
            if (sd < 0.75f) {
                float cov = clampf(0.5f - sd, 0.0f, 1.0f);
                row[x] = blend565_sw(row[x], sr, sg, sb, cov * 0.92f);
            }
        }
    }
}

// ============================================================================
// 4. Turned Center Pinion Cap
// ============================================================================

static void draw_center_pinion(uint16_t *fb, float cx, float cy, const metal_pal_t *p,
                               int fin_id, float lx, float ly, bool eco_8col, float dim) {
    const float rad = 9.0f;
    int x0 = (int)(cx - rad - 2.0f), x1 = (int)(cx + rad + 2.0f);
    int y0 = (int)(cy - rad - 2.0f), y1 = (int)(cy + rad + 2.0f);
    for (int y = y0; y <= y1; y++) {
        if ((unsigned)y >= WATCH_H) continue;
        uint16_t *row = fb + y * WATCH_W;
        float dy = (float)y - cy;
        for (int x = x0; x <= x1; x++) {
            if ((unsigned)x >= WATCH_W) continue;
            float dx = (float)x - cx;
            float d = sqrtf(dx * dx + dy * dy);
            if (d > rad + 0.75f) continue;
            if (eco_8col) {
                if (d <= rad) row[x] = rgb565_sw(p->eco_r, p->eco_g, p->eco_b);
                continue;
            }
            float cov = clampf(rad - d + 0.5f, 0.0f, 1.0f);
            // Domed polished pinion cap with signature micro-arbor pinpoint
            if (d < 2.4f) {
                float jc = clampf(2.4f - d, 0.0f, 1.0f);
                if (fin_id == WATCH_FINISH_STEALTH) {
                    // Authentic subtle silver-steel arbor pinpoint in dark PVD cap
                    row[x] = blend565_sw(row[x], (uint8_t)(168.0f * dim),
                                         (uint8_t)(174.0f * dim), (uint8_t)(184.0f * dim), jc);
                } else {
                    row[x] = blend565_sw(row[x], (uint8_t)(p->sh_r * 0.5f * dim),
                                         (uint8_t)(p->sh_g * 0.5f * dim),
                                         (uint8_t)(p->sh_b * 0.5f * dim), jc);
                }
            } else {
                float nx = dx / rad * 0.7f, ny = dy / rad * 0.7f;
                float nz = sqrtf(fmaxf(0.1f, 1.0f - nx * nx - ny * ny));
                float ndl = clampf(nx * lx + ny * ly + nz * 0.9f, 0.0f, 1.0f);
                float sh = clampf(0.25f + 0.75f * ndl, 0.0f, 1.0f);
                uint8_t rr = (uint8_t)clampf((p->sh_r + (p->hi_r - p->sh_r) * sh) * dim, 0.0f, 255.0f);
                uint8_t gg = (uint8_t)clampf((p->sh_g + (p->hi_g - p->sh_g) * sh) * dim, 0.0f, 255.0f);
                uint8_t bb = (uint8_t)clampf((p->sh_b + (p->hi_b - p->sh_b) * sh) * dim, 0.0f, 255.0f);
                row[x] = blend565_sw(row[x], rr, gg, bb, cov);
            }
        }
    }
}

// ============================================================================
// 5. Minimal Smoked-Glass Watch Control & App Switcher Drawer (Awake Only)
// ============================================================================

typedef struct {
    int x, y, w, h, r;
    const char *label;
} wd_rect_t;

static const wd_rect_t kDrawerBtns[WD_COUNT] = {
    // Row 1: Collector Finish (4 pills, y=104)
    [WD_FIN_GOLD]   = { 76, 102, 74, 38, 12, "GOLD"},
    [WD_FIN_PLAT]   = {156, 102, 74, 38, 12, "PLAT"},
    [WD_FIN_ROSE]   = {236, 102, 74, 38, 12, "ROSE"},
    [WD_FIN_DARK]   = {316, 102, 74, 38, 12, "DARK"},

    // Row 2: Low-Power Idle Mode (3 pills, y=170)
    [WD_IDLE_FULL]  = { 66, 170, 106, 40, 13, "AOD->ECO"},
    [WD_IDLE_ECO8]  = {180, 170, 106, 40, 13, "ECO NOW"},
    [WD_IDLE_OFF]   = {294, 170, 106, 40, 13, "BLK SLEEP"},

    // Row 3: Quick Actions (2 pills, y=236)
    [WD_ACT_SYNC]   = { 90, 236, 136, 40, 13, "NTP SYNC"},
    [WD_ACT_SLEEP]  = {240, 236, 136, 40, 13, "SLEEP NOW"},

    // Row 4: 1-Tap OTA App Switcher (4 pills, y=308)
    [WD_OTA_HEX]    = { 76, 308, 74, 42, 13, "HEX"},
    [WD_OTA_PLAY]   = {156, 308, 74, 42, 13, "PLAY"},
    [WD_OTA_GEMINI] = {236, 308, 74, 42, 13, "GEM"},
    [WD_OTA_MUSE]   = {316, 308, 74, 42, 13, "MUSE"},
};

watch_drawer_btn_t watch_drawer_hit(int x, int y) {
    for (int i = 0; i < WD_COUNT; i++) {
        const wd_rect_t *b = &kDrawerBtns[i];
        if (x >= b->x && x <= b->x + b->w && y >= b->y && y <= b->y + b->h) {
            return (watch_drawer_btn_t)i;
        }
    }
    return WD_NONE;
}

static void draw_drawer(const watch_view_t *v, uint16_t *fb, const metal_pal_t *p) {
    // Blazing-fast pure matte obsidian drawer (<2 ms render -> instant 100 Hz touch response!)
    memset(fb, 0, (size_t)WATCH_W * WATCH_H * sizeof(uint16_t));

    uint16_t c_acc = rgb565_sw((uint8_t)p->hi_r, (uint8_t)p->hi_g, (uint8_t)p->hi_b);
    uint16_t c_lbl = rgb565_sw(148, 146, 152);
    uint16_t c_dim = rgb565_sw(96, 94, 102);

    char hdr[32];
    if (v->battery_pct >= 0.0f) {
        snprintf(hdr, sizeof(hdr), "%02d:%02d  BAT %d%%%s",
                 v->hour, v->min, (int)(v->battery_pct + 0.5f), v->usb_in ? "+" : "");
    } else {
        snprintf(hdr, sizeof(hdr), "%02d:%02d  MOVADO", v->hour, v->min);
    }
    draw_text_spaced(fb, WATCH_CX, 46, hdr, 2, 1, c_acc);
    draw_text_spaced(fb, WATCH_CX, 82, "FINISH", 1, 2, c_lbl);
    draw_text_spaced(fb, WATCH_CX, 152, "LOW-POWER IDLE MODE", 1, 2, c_lbl);
    draw_text_spaced(fb, WATCH_CX, 290, "SWITCH APP", 1, 2, c_lbl);

    for (int i = 0; i < WD_COUNT; i++) {
        const wd_rect_t *b = &kDrawerBtns[i];
        bool selected = false;
        bool disabled = false;
        if (i >= WD_FIN_GOLD && i <= WD_FIN_DARK) {
            selected = ((int)v->finish == (i - WD_FIN_GOLD));
        } else if (i >= WD_IDLE_FULL && i <= WD_IDLE_OFF) {
            selected = ((int)v->idle_mode == (i - WD_IDLE_FULL));
        } else if (i >= WD_OTA_HEX && i <= WD_OTA_MUSE) {
            disabled = !v->slot_valid[i - WD_OTA_HEX];
        }
        bool pressed = (v->drawer_pressed == i);

        uint16_t border_c = disabled ? rgb565_sw(26, 26, 30) :
                            (selected ? rgb565_sw((uint8_t)p->hi_r, (uint8_t)p->hi_g, (uint8_t)p->hi_b)
                                      : rgb565_sw(74, 72, 82));
        uint16_t fill_c = disabled ? rgb565_sw(12, 12, 14) :
                          (selected ? rgb565_sw((uint8_t)p->mid_r, (uint8_t)p->mid_g, (uint8_t)p->mid_b)
                                    : (pressed ? rgb565_sw(66, 66, 74) : rgb565_sw(22, 22, 26)));

        fill_round_rect_fast(fb, b->x, b->y, b->w, b->h, b->r, border_c);
        fill_round_rect_fast(fb, b->x + 2, b->y + 2, b->w - 4, b->h - 4, b->r - 2, fill_c);

        uint16_t tc;
        if (disabled) {
            tc = c_dim;
        } else if (selected) {
            // Keep selected text legible on dark granite fill!
            tc = (v->finish == WATCH_FINISH_STEALTH) ? rgb565_sw(232, 236, 244) : rgb565_sw(10, 10, 12);
        } else {
            tc = rgb565_sw(238, 238, 244);
        }
        draw_text_spaced(fb, b->x + b->w / 2, b->y + (b->h - 7) / 2, b->label, 1, 1, tc);
    }

    draw_text_spaced(fb, WATCH_CX, 376, "TAP OUTSIDE TO CLOSE", 1, 1, c_dim);
}

// ============================================================================
// Public Frame Entry Point
// ============================================================================

void watch_dial_render(const watch_view_t *v, uint16_t *fb) {
    watch_finish_t fin = v->finish;
    if ((int)fin < 0 || fin >= WATCH_FINISH_COUNT) fin = WATCH_FINISH_GOLD;
    const metal_pal_t *p = &kMetals[fin];

    // Fast path: when drawer is open, draw crisp obsidian drawer directly (<2 ms!)
    if (v->drawer_open) {
        draw_drawer(v, fb, p);
        return;
    }

    // 1. Pure pitch-black AMOLED lacquer dial (#000000 = 0 mA OLED draw!)
    memset(fb, 0, (size_t)WATCH_W * WATCH_H * sizeof(uint16_t));

    float cx = (float)(WATCH_CX + (v->awake ? 0 : v->shift_x));
    float cy = (float)(WATCH_CY + (v->awake ? 0 : v->shift_y));

    // In static AOD full-color, keep crisp subtle tone; in awake mode, full luminous sheen!
    float dim = v->awake ? 1.0f : 0.88f;
    float lx = v->awake ? clampf(v->light_x, -1.0f, 1.0f) : -0.35f;
    float ly = v->awake ? clampf(v->light_y, -1.0f, 1.0f) : -0.45f;

    // 2. Authentic Movado curved bottom-rim signature: "SWISS   MOVADO   MADE"
    //    (Curved cleanly along the 6-o'clock rim at r = 207 px, matching the real Museum dial!)
    if (v->awake && !v->eco_8col_active) {
        draw_curved_bottom_text(fb, cx, cy, 207.0f,   0.0f, 3.65f, 1.85f, "MOVADO",
                                p->sig_r, p->sig_g, p->sig_b);
        uint8_t sr = (uint8_t)(p->sig_r * 3 / 4);
        uint8_t sg = (uint8_t)(p->sig_g * 3 / 4);
        uint8_t sb = (uint8_t)(p->sig_b * 3 / 4);
        draw_curved_bottom_text(fb, cx, cy, 207.5f, -19.2f, 2.35f, 1.25f, "SWISS", sr, sg, sb);
        draw_curved_bottom_text(fb, cx, cy, 207.5f, +18.6f, 2.35f, 1.25f, "MADE",  sr, sg, sb);

        // Subtle mid-lower overlays (NTP sync / Finish swipe confirmation / Date+Bat peek)
        uint16_t c_sig = rgb565_sw(p->sig_r, p->sig_g, p->sig_b);
        if (v->syncing_ntp) {
            draw_text_spaced(fb, (int)cx, (int)cy + 126, "SYNCING TIME...", 1, 2, c_sig);
        } else if (v->show_finish_toast) {
            // Sleek dark obsidian pill confirming the newly swiped finish!
            int pw = 162, ph = 26;
            int px = (int)cx - pw / 2, py = (int)cy + 114;
            fill_round_rect_fast(fb, px, py, pw, ph, 13, rgb565_sw(p->sig_r / 2, p->sig_g / 2, p->sig_b / 2));
            fill_round_rect_fast(fb, px + 1, py + 1, pw - 2, ph - 2, 12, rgb565_sw(14, 15, 18));
            draw_text_spaced(fb, (int)cx, py + 9, p->name, 1, 2,
                             rgb565_sw((uint8_t)fmaxf(p->hi_r, 165.0f),
                                       (uint8_t)fmaxf(p->hi_g, 170.0f),
                                       (uint8_t)fmaxf(p->hi_b, 178.0f)));
        } else if (v->show_peek) {
            static const char *kDays[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
            char info[32];
            int wd = (v->wday >= 0 && v->wday < 7) ? v->wday : 0;
            if (v->battery_pct >= 0.0f) {
                snprintf(info, sizeof(info), "%s %02d  %d%%", kDays[wd], v->mday, (int)(v->battery_pct + 0.5f));
            } else {
                snprintf(info, sizeof(info), "%s %02d", kDays[wd], v->mday);
            }
            draw_text_spaced(fb, (int)cx, (int)cy + 124, info, 1, 2, c_sig);
        }
    }

    // 3. The Iconic 12 o'clock Concave Museum Sun Dot
    draw_museum_sun_dot(fb, cx, cy - 166.0f, 22.0f, p, (int)fin, lx, ly, v->eco_8col_active, dim);

    // 4. Compute exact hand angles (clockwise from 12 o'clock)
    float sec_f  = v->awake ? ((float)v->sec + clampf(v->subsec, 0.0f, 0.999f)) : 0.0f;
    float min_f  = (float)(v->min % 60) + (sec_f / 60.0f);
    float hour_f = (float)(v->hour % 12) + (min_f / 60.0f);

    float ang_hour = hour_f * (2.0f * (float)M_PI / 12.0f);
    float ang_min  = min_f  * (2.0f * (float)M_PI / 60.0f);
    float ang_sec  = sec_f  * (2.0f * (float)M_PI / 60.0f);

    // 5. Sculpted Faceted Dauphine Hour & Minute Hands
    draw_dauphine_hand(fb, cx, cy, ang_hour, 122.0f, 24.0f, 11.5f, p, lx, ly, v->eco_8col_active, dim);
    draw_dauphine_hand(fb, cx, cy, ang_min,  184.0f, 28.0f,  9.0f, p, lx, ly, v->eco_8col_active, dim);

    // 6. Whisper-Thin Sweep Second Hand (Awake Only!)
    if (v->awake && !v->eco_8col_active) {
        draw_second_hand(fb, cx, cy, ang_sec, p);
    }

    // 7. Turned Metallic Center Pinion Cap
    draw_center_pinion(fb, cx, cy, p, (int)fin, lx, ly, v->eco_8col_active, dim);
}
