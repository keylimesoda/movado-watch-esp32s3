#include "watch_dial.h"
#include "watch_sig_mask.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// Physically-Based Horological Metal Rendering + Emissive AMOLED sRGB Transfer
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

// Fast 512-entry ACES Filmic + OLED sRGB OETF (linear radiance [0..3.0] -> 8-bit sRGB)
#define TONE_LUT_N 512
#define TONE_MAX_L 3.0f
static uint8_t s_tone_lut[TONE_LUT_N];
static bool    s_tone_ready = false;

static void init_tone_lut(void) {
    if (s_tone_ready) return;
    for (int i = 0; i < TONE_LUT_N; i++) {
        float x = ((float)i / (float)(TONE_LUT_N - 1)) * TONE_MAX_L;
        // ACES Filmic curve: preserves rich metallic midtones & rolls off softbox speculars naturally
        float aces = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
        aces = clampf(aces, 0.0f, 1.0f);
        // Exact IEC 61966-2-1 sRGB OETF calibrated for emissive CO5300 AMOLED
        float srgb = (aces <= 0.0031308f) ? (12.92f * aces)
                                          : (1.055f * powf(aces, 1.0f / 2.4f) - 0.055f);
        int v = (int)(clampf(srgb, 0.0f, 1.0f) * 255.0f + 0.5f);
        s_tone_lut[i] = (uint8_t)v;
    }
    s_tone_ready = true;
}

static inline uint8_t linear_to_oled_u8(float lin) {
    if (lin <= 0.0f) return 0;
    float idx_f = lin * ((float)(TONE_LUT_N - 1) / TONE_MAX_L);
    int idx = (int)(idx_f + 0.5f);
    if (idx >= TONE_LUT_N) idx = TONE_LUT_N - 1;
    return s_tone_lut[idx];
}

// ============================================================================
// Compact 5x7 UI Font (for Drawer, Peek & Finish Toast) + Fast Rounded Rect
// ============================================================================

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
// Physical Optical Material Constants (Johnson & Christy / Rakic at 615/540/465nm)
// ============================================================================

typedef struct {
    const char *name;
    // Normal-incidence Fresnel reflectance F0(lambda) in linear RGB
    float f0_r, f0_g, f0_b;
    // Grazing-angle Fresnel reflectance F90(lambda)
    float f90_r, f90_g, f90_b;
    // Diffuse mineral albedo (0.0 for pure metals; subtle dark charcoal for Blackboard Slate!)
    float diff_r, diff_g, diff_b;
    // Microfacet roughness (lower = sharper studio mirror contrast)
    float roughness;
    // Specular exposure trim
    float spec_gain;
    // Signature ink tone (sRGB)
    uint8_t sig_r, sig_g, sig_b;
    // Drawer UI accent (sRGB)
    uint8_t ui_hi_r, ui_hi_g, ui_hi_b;
    uint8_t ui_mid_r, ui_mid_g, ui_mid_b;
    // 1-bit-calibrated Eco 8-Color RGB (channels strictly 0 or 255 for CO5300 0x39)
    uint8_t eco_r, eco_g, eco_b;
} pbr_material_t;

static const pbr_material_t kMaterials[WATCH_FINISH_COUNT] = {
    [WATCH_FINISH_GOLD] = {
        // 18k Yellow Gold (Au 75%, Ag 12.5%, Cu 12.5%): rich warm gold + pale champagne grazing!
        .name = "18K GOLD",
        .f0_r = 0.985f, .f0_g = 0.765f, .f0_b = 0.315f,
        .f90_r = 1.00f, .f90_g = 0.97f, .f90_b = 0.85f,
        .diff_r = 0.0f, .diff_g = 0.0f, .diff_b = 0.0f,
        .roughness = 0.21f, .spec_gain = 1.15f,
        .sig_r = 166, .sig_g = 138, .sig_b = 76,
        .ui_hi_r = 250, .ui_hi_g = 224, .ui_hi_b = 140,
        .ui_mid_r = 205, .ui_mid_g = 166, .ui_mid_b = 70,
        .eco_r = 255, .eco_g = 255, .eco_b = 0,
    },
    [WATCH_FINISH_PLATINUM] = {
        // Pt 950 Mirror Platinum: authentic subtle warm silver-grey (R>G>B), razor mirror contrast!
        .name = "PLATINUM 950",
        .f0_r = 0.765f, .f0_g = 0.742f, .f0_b = 0.695f,
        .f90_r = 1.00f, .f90_g = 0.995f, .f90_b = 0.985f,
        .diff_r = 0.0f, .diff_g = 0.0f, .diff_b = 0.0f,
        .roughness = 0.15f, .spec_gain = 1.18f,
        .sig_r = 154, .sig_g = 152, .sig_b = 148,
        .ui_hi_r = 236, .ui_hi_g = 234, .ui_hi_b = 228,
        .ui_mid_r = 176, .ui_mid_g = 174, .ui_mid_b = 168,
        .eco_r = 255, .eco_g = 255, .eco_b = 255,
    },
    [WATCH_FINISH_ROSE] = {
        // 18k 5N Swiss Rose Gold (Au 75%, Cu 22%, Ag 3%): luminous copper-blush + warm champagne rim!
        .name = "5N ROSE GOLD",
        .f0_r = 0.972f, .f0_g = 0.615f, .f0_b = 0.465f,
        .f90_r = 1.00f, .f90_g = 0.92f, .f90_b = 0.85f,
        .diff_r = 0.0f, .diff_g = 0.0f, .diff_b = 0.0f,
        .roughness = 0.19f, .spec_gain = 1.16f,
        .sig_r = 168, .sig_g = 118, .sig_b = 98,
        .ui_hi_r = 250, .ui_hi_g = 204, .ui_hi_b = 178,
        .ui_mid_r = 204, .ui_mid_g = 136, .ui_mid_b = 108,
        .eco_r = 255, .eco_g = 255, .eco_b = 0,
    },
    [WATCH_FINISH_STEALTH] = {
        // Matte Blackboard Slate / Black DLC PVD: ultra-dark mineral slate body (~4% reflectance)
        // with whisper-fine directional graphite bevel sheen on the OLED!
        .name = "BLACK SLATE",
        .f0_r = 0.024f, .f0_g = 0.025f, .f0_b = 0.028f,
        .f90_r = 0.105f, .f90_g = 0.110f, .f90_b = 0.122f,
        .diff_r = 0.0085f, .diff_g = 0.0092f, .diff_b = 0.0105f,
        .roughness = 0.36f, .spec_gain = 1.05f,
        .sig_r = 144, .sig_g = 148, .sig_b = 156,
        .ui_hi_r = 120, .ui_hi_g = 126, .ui_hi_b = 138,
        .ui_mid_r = 40, .ui_mid_g = 43, .ui_mid_b = 50,
        .eco_r = 0, .eco_g = 255, .eco_b = 255,
    },
};

// ============================================================================
// Watchmaker's Virtual Photography Studio (Softbox + Negative-Fill Black Card + Rim Strip)
// Evaluates physically-based radiance reflected off normal (nx,ny,nz) toward viewer (0,0,1)
// ============================================================================

static void eval_pbr_surface(float nx, float ny, float nz,
                             float lx, float ly, float aniso_boost,
                             const pbr_material_t *m, float dim,
                             float *out_r, float *out_g, float *out_b) {
    // Normalize studio key softbox direction from live IMU tilt
    float llen = sqrtf(lx * lx + ly * ly + 1.15f * 1.15f);
    float kx = lx / llen, ky = ly / llen, kz = 1.15f / llen;

    // View vector V = (0, 0, 1) -> N.V = nz
    float ndv = clampf(nz, 0.04f, 1.0f);

    // Reflection vector R = 2(N.V)N - V
    float rx = 2.0f * ndv * nx;
    float ry = 2.0f * ndv * ny;
    float rz = 2.0f * ndv * nz - 1.0f;

    // 1. Primary Studio Overhead Softbox (warm D65 watch studio diffuser)
    float r_dot_k = clampf(rx * kx + ry * ky + rz * kz, 0.0f, 1.0f);
    float spec_exp = 2.0f / (m->roughness * m->roughness + 0.015f);
    float softbox_core = powf(r_dot_k, spec_exp * 0.16f) * 1.38f;
    float softbox_hot  = powf(r_dot_k, spec_exp * 0.85f) * 1.15f;

    // 2. Negative-Fill "Black Card" opposite the key light (creates deep velvety luxury contrast!)
    float neg_dot = clampf(-(rx * kx + ry * ky) * 0.90f + rz * 0.30f, 0.0f, 1.0f);
    float black_flag = 1.0f - 0.82f * powf(neg_dot, 1.85f);

    // 3. Secondary Cool Silver Rim Strip Card (~135 deg from key) so shadow bevels stay sculpted!
    float rim_x = -ky * 0.75f - kx * 0.55f;
    float rim_y =  kx * 0.75f - ky * 0.55f;
    float rim_z =  0.55f;
    float rlen = sqrtf(rim_x * rim_x + rim_y * rim_y + rim_z * rim_z);
    float r_dot_rim = clampf((rx * rim_x + ry * rim_y + rz * rim_z) / rlen, 0.0f, 1.0f);
    float rim_card = powf(r_dot_rim, 4.5f) * 0.44f;

    // 4. Studio dome ambient (warm top, cool deep bottom)
    float dome = 0.11f + 0.14f * clampf(rz * 0.5f + 0.5f, 0.0f, 1.0f);

    // Combined incident studio environment radiance (linear)
    float env_r = (dome * 1.02f + (softbox_core * 1.03f + softbox_hot * 1.04f) + rim_card * 0.94f) * black_flag;
    float env_g = (dome * 1.00f + (softbox_core * 1.00f + softbox_hot * 1.00f) + rim_card * 0.98f) * black_flag;
    float env_b = (dome * 0.96f + (softbox_core * 0.95f + softbox_hot * 0.96f) + rim_card * 1.06f) * black_flag;

    // Anisotropic brushed/spun light streak modulation
    float ab = 1.0f + aniso_boost;
    env_r *= ab; env_g *= ab; env_b *= ab;

    // Schlick Fresnel F(N.V, lambda): transitions from F0 at head-on to F90 at grazing angles!
    float omt = 1.0f - ndv;
    float omt2 = omt * omt;
    float f_pow = omt2 * omt2 * omt;
    float fr = m->f0_r + (m->f90_r - m->f0_r) * f_pow;
    float fg = m->f0_g + (m->f90_g - m->f0_g) * f_pow;
    float fb = m->f0_b + (m->f90_b - m->f0_b) * f_pow;

    // Diffuse term (zero for pure metals; subtle dark blackboard mineral response for Slate!)
    float ndl = clampf(nx * kx + ny * ky + nz * kz, 0.0f, 1.0f);
    float diff_l = (0.30f + 0.95f * ndl);

    *out_r = (m->diff_r * diff_l + fr * env_r * m->spec_gain) * dim;
    *out_g = (m->diff_g * diff_l + fg * env_g * m->spec_gain) * dim;
    *out_b = (m->diff_b * diff_l + fb * env_b * m->spec_gain) * dim;
}

// ============================================================================
// 1. Pre-Baked 4x Lanczos Curved Rim Signature ("SWISS  MOVADO  MADE")
// ============================================================================

static void draw_baked_signature(uint16_t *fb, int ox, int oy, const pbr_material_t *m) {
    uint8_t sr = m->sig_r, sg = m->sig_g, sb = m->sig_b;
    for (int j = 0; j < WATCH_SIG_H; j++) {
        int py = WATCH_SIG_Y0 + oy + j;
        if ((unsigned)py >= WATCH_H) continue;
        uint16_t *row = fb + py * WATCH_W;
        const uint8_t *arow = kWatchSigAlpha + j * WATCH_SIG_W;
        for (int i = 0; i < WATCH_SIG_W; i++) {
            uint8_t a = arow[i];
            if (a == 0) continue;
            int px = WATCH_SIG_X0 + ox + i;
            if ((unsigned)px >= WATCH_W) continue;
            if (a >= 250) {
                row[px] = rgb565_sw(sr, sg, sb);
            } else {
                // Fast pre-multiplied blend onto pure #000000 lacquer dial
                uint8_t rr = (uint8_t)(((uint32_t)sr * a) >> 8);
                uint8_t gg = (uint8_t)(((uint32_t)sg * a) >> 8);
                uint8_t bb = (uint8_t)(((uint32_t)sb * a) >> 8);
                row[px] = rgb565_sw(rr, gg, bb);
            }
        }
    }
}

// ============================================================================
// 2. Iconic 12 o'clock Concave Spun-Metal Museum Sun Dot (PBR + Anisotropic Lathe)
// ============================================================================

#define SUN_SPR_SZ 52
static uint16_t s_sun_spr[SUN_SPR_SZ * SUN_SPR_SZ];
static bool     s_sun_valid = false;
static int      s_sun_fin = -1;
static float    s_sun_lx = 99.0f, s_sun_ly = 99.0f, s_sun_dim = -1.0f;

static void draw_museum_sun_dot(uint16_t *fb, float cx, float cy, float rad,
                                const pbr_material_t *m, int fin_id, float lx, float ly,
                                bool eco_8col, float dim) {
    if (eco_8col) {
        uint16_t ec = rgb565_sw(m->eco_r, m->eco_g, m->eco_b);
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
        fabsf(s_sun_lx - lx) > 0.02f || fabsf(s_sun_ly - ly) > 0.02f) {
        s_sun_valid = true;
        s_sun_fin = fin_id;
        s_sun_lx = lx;
        s_sun_ly = ly;
        s_sun_dim = dim;

        float light_ang = atan2f(ly, lx) + 0.55f;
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
                // Authentic concave spun bowl + narrow turned outer lip bevel (u > 0.86)
                float slope = (u > 0.86f) ? (0.48f * (u - 0.86f) / 0.14f) : (-0.58f * u);
                float inv_d = (d > 1e-4f) ? (1.0f / d) : 0.0f;
                float nx = dx * inv_d * slope;
                float ny = dy * inv_d * slope;
                float nz = sqrtf(fmaxf(0.08f, 1.0f - nx * nx - ny * ny));

                // Radial lathe-turned anisotropic bowtie reflection + micro concentric grooves!
                float ang = atan2f(dy, dx);
                float bowtie = 0.28f * cosf(2.0f * (ang - light_ang)) * (0.20f + 0.80f * u);
                float groove = 0.055f * sinf(d * 2.8f);
                float aniso = bowtie + groove;

                // Subtle razor rim glint on outer chamfer (especially classy on Black Slate!)
                if (u > 0.88f) {
                    float lip_w = 1.0f - fabsf(u - 0.94f) / 0.08f;
                    if (lip_w > 0.0f) aniso += lip_w * 0.45f;
                }

                float lr, lg, lb;
                eval_pbr_surface(nx, ny, nz, lx, ly, aniso, m, dim, &lr, &lg, &lb);
                uint8_t rr = (uint8_t)((float)linear_to_oled_u8(lr) * cov);
                uint8_t gg = (uint8_t)((float)linear_to_oled_u8(lg) * cov);
                uint8_t bb = (uint8_t)((float)linear_to_oled_u8(lb) * cov);
                s_sun_spr[j * SUN_SPR_SZ + i] = rgb565_sw(rr, gg, bb);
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
// 3. Sculpted Faceted Dauphine Hand (True 3D Bevel Normals + Studio PBR!)
// ============================================================================

static void draw_dauphine_hand(uint16_t *fb, float cx, float cy, float angle_rad,
                               float len, float tail, float half_w,
                               const pbr_material_t *m, float lx, float ly,
                               bool eco_8col, float dim) {
    float fx = sinf(angle_rad), fy = -cosf(angle_rad);
    float rx = cosf(angle_rad), ry =  sinf(angle_rad);

    float vx[4] = { cx + fx * len, cx - fx * tail, cx + rx * half_w, cx - rx * half_w };
    float vy[4] = { cy + fy * len, cy - fy * tail, cy + ry * half_w, cy - ry * half_w };
    float minxf = vx[0], maxxf = vx[0], minyf = vy[0], maxyf = vy[0];
    for (int i = 1; i < 4; i++) {
        if (vx[i] < minxf) minxf = vx[i];
        if (vx[i] > maxxf) maxxf = vx[i];
        if (vy[i] < minyf) minyf = vy[i];
        if (vy[i] > maxyf) maxyf = vy[i];
    }
    int x0 = (int)floorf(minxf - 2.0f), x1 = (int)ceilf(maxxf + 2.0f);
    int y0 = (int)floorf(minyf - 2.0f), y1 = (int)ceilf(maxyf + 2.0f);
    if (x0 < 0) x0 = 0;
    if (x1 >= WATCH_W) x1 = WATCH_W - 1;
    if (y0 < 0) y0 = 0;
    if (y1 >= WATCH_H) y1 = WATCH_H - 1;

    // Exact 3D normals of Left Bevel (-40 deg), Center Ridge (0 deg), Right Bevel (+40 deg)!
    // Evaluated ONCE per hand -> full Cook-Torrance PBR at 35+ FPS!
    const float bevel_s = 0.643f; // sin(40 deg)
    const float bevel_c = 0.766f;
    float l_r, l_g, l_b;   // Left facet linear radiance
    float r_r, r_g, r_b;   // Right facet linear radiance
    float c_r, c_g, c_b;   // Center diamond-cut ridge radiance
    eval_pbr_surface(-rx * bevel_s, -ry * bevel_s, bevel_c, lx, ly, 0.0f, m, dim, &l_r, &l_g, &l_b);
    eval_pbr_surface( rx * bevel_s,  ry * bevel_s, bevel_c, lx, ly, 0.0f, m, dim, &r_r, &r_g, &r_b);
    eval_pbr_surface( 0.0f,          0.0f,         1.0f,    lx, ly, 0.22f, m, dim, &c_r, &c_g, &c_b);

    // Subtle grazing outer-edge chamfer glint (catches studio light on both sides!)
    float e_r = (c_r + l_r + r_r) * 0.42f;
    float e_g = (c_g + l_g + r_g) * 0.42f;
    float e_b = (c_b + l_b + r_b) * 0.42f;

    float inv_n_fwd  = 1.0f / sqrtf(1.0f + (half_w / len)  * (half_w / len));
    float inv_n_back = 1.0f / sqrtf(1.0f + (half_w / tail) * (half_w / tail));
    const float tip_w = 0.72f;

    for (int y = y0; y <= y1; y++) {
        uint16_t *row = fb + y * WATCH_W;
        float dy = (float)y - cy;
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float s = dx * fx + dy * fy;
            float w = dx * rx + dy * ry;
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
                if (sd <= 0.05f) row[x] = rgb565_sw(m->eco_r, m->eco_g, m->eco_b);
                continue;
            }

            float cov = clampf(0.5f - sd, 0.0f, 1.0f);
            // Smooth 1.0px diamond ridge transition between left & right physical facets
            float ft = clampf(0.5f + w * 0.90f, 0.0f, 1.0f);
            float lr = l_r + (r_r - l_r) * ft;
            float lg = l_g + (r_g - l_g) * ft;
            float lb = l_b + (r_b - l_b) * ft;

            // Fine longitudinal reflection taper along blade
            float lgrad = 1.0f + 0.12f * (s / len);
            lr *= lgrad; lg *= lgrad; lb *= lgrad;

            // Razor diamond-cut ridge micro-highlight right along w = 0
            if (aw < 1.15f) {
                float rk = (1.0f - aw / 1.15f) * 0.42f;
                lr = lr * (1.0f - rk) + c_r * rk;
                lg = lg * (1.0f - rk) + c_g * rk;
                lb = lb * (1.0f - rk) + c_b * rk;
            }
            // Subtle outer edge chamfer catchlight (keeps Black Slate bevel crisp!)
            if (sd > -1.35f && sd < 0.0f) {
                float ek = (1.0f + sd / 1.35f) * 0.30f;
                lr += e_r * ek; lg += e_g * ek; lb += e_b * ek;
            }

            uint8_t rr = linear_to_oled_u8(lr);
            uint8_t gg = linear_to_oled_u8(lg);
            uint8_t bb = linear_to_oled_u8(lb);
            row[x] = blend565_sw(row[x], rr, gg, bb, cov);
        }
    }
}

// ============================================================================
// 4. Whisper-Thin Sweep Second Hand (Awake Only!)
// ============================================================================

static void draw_second_hand(uint16_t *fb, float cx, float cy, float angle_rad,
                             const pbr_material_t *m, float lx, float ly) {
    float fx = sinf(angle_rad), fy = -cosf(angle_rad);
    float rx = cosf(angle_rad), ry =  sinf(angle_rad);
    const float len = 184.0f;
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

    // Cylindrical wire specular highlight evaluated once for the second hand!
    float lr, lg, lb;
    eval_pbr_surface(rx * 0.25f, ry * 0.25f, 0.968f, lx, ly, 0.10f, m, 0.92f, &lr, &lg, &lb);
    uint8_t sr = linear_to_oled_u8(lr);
    uint8_t sg = linear_to_oled_u8(lg);
    uint8_t sb = linear_to_oled_u8(lb);

    for (int y = y0; y <= y1; y++) {
        uint16_t *row = fb + y * WATCH_W;
        float dy = (float)y - cy;
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float s = dx * fx + dy * fy;
            if (s < -tail - 1.5f || s > len + 1.5f) continue;
            float aw = fabsf(dx * rx + dy * ry);
            float hw = (s < 0.0f) ? 1.30f : (1.10f - 0.50f * (s / len));
            float sd = aw - hw;
            if (s > len) sd = fmaxf(sd, s - len);
            if (s < -tail) sd = fmaxf(sd, -tail - s);
            if (sd < 0.75f) {
                float cov = clampf(0.5f - sd, 0.0f, 1.0f);
                row[x] = blend565_sw(row[x], sr, sg, sb, cov * 0.94f);
            }
        }
    }
}

// ============================================================================
// 5. Turned Metallic Center Pinion Cap
// ============================================================================

static void draw_center_pinion(uint16_t *fb, float cx, float cy, const pbr_material_t *m,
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
                if (d <= rad) row[x] = rgb565_sw(m->eco_r, m->eco_g, m->eco_b);
                continue;
            }
            float cov = clampf(rad - d + 0.5f, 0.0f, 1.0f);
            if (d < 2.2f) {
                float jc = clampf(2.2f - d, 0.0f, 1.0f);
                if (fin_id == WATCH_FINISH_STEALTH) {
                    // Authentic steel arbor pinpoint inside dark slate PVD cap
                    row[x] = blend565_sw(row[x], (uint8_t)(138.0f * dim),
                                         (uint8_t)(142.0f * dim), (uint8_t)(150.0f * dim), jc);
                } else {
                    row[x] = blend565_sw(row[x], 18, 16, 14, jc);
                }
            } else {
                float nx = (dx / rad) * 0.65f, ny = (dy / rad) * 0.65f;
                float nz = sqrtf(fmaxf(0.12f, 1.0f - nx * nx - ny * ny));
                float lr, lg, lb;
                eval_pbr_surface(nx, ny, nz, lx, ly, 0.0f, m, dim, &lr, &lg, &lb);
                row[x] = blend565_sw(row[x], linear_to_oled_u8(lr),
                                     linear_to_oled_u8(lg), linear_to_oled_u8(lb), cov);
            }
        }
    }
}

// ============================================================================
// 6. Minimal Matte Obsidian Watch Control & App Switcher Drawer
// ============================================================================

typedef struct {
    int x, y, w, h, r;
    const char *label;
} wd_rect_t;

static const wd_rect_t kDrawerBtns[WD_COUNT] = {
    [WD_FIN_GOLD]   = { 76, 102, 74, 38, 12, "GOLD"},
    [WD_FIN_PLAT]   = {156, 102, 74, 38, 12, "PLAT"},
    [WD_FIN_ROSE]   = {236, 102, 74, 38, 12, "ROSE"},
    [WD_FIN_DARK]   = {316, 102, 74, 38, 12, "SLATE"},

    [WD_IDLE_FULL]  = { 66, 170, 106, 40, 13, "AOD->ECO"},
    [WD_IDLE_ECO8]  = {180, 170, 106, 40, 13, "ECO NOW"},
    [WD_IDLE_OFF]   = {294, 170, 106, 40, 13, "BLK SLEEP"},

    [WD_ACT_SYNC]   = { 90, 236, 136, 40, 13, "NTP SYNC"},
    [WD_ACT_SLEEP]  = {240, 236, 136, 40, 13, "SLEEP NOW"},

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

static void draw_drawer(const watch_view_t *v, uint16_t *fb, const pbr_material_t *m) {
    memset(fb, 0, (size_t)WATCH_W * WATCH_H * sizeof(uint16_t));

    uint16_t c_acc = rgb565_sw(m->ui_hi_r, m->ui_hi_g, m->ui_hi_b);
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
                            (selected ? rgb565_sw(m->ui_hi_r, m->ui_hi_g, m->ui_hi_b)
                                      : rgb565_sw(74, 72, 82));
        uint16_t fill_c = disabled ? rgb565_sw(12, 12, 14) :
                          (selected ? rgb565_sw(m->ui_mid_r, m->ui_mid_g, m->ui_mid_b)
                                    : (pressed ? rgb565_sw(66, 66, 74) : rgb565_sw(22, 22, 26)));

        fill_round_rect_fast(fb, b->x, b->y, b->w, b->h, b->r, border_c);
        fill_round_rect_fast(fb, b->x + 2, b->y + 2, b->w - 4, b->h - 4, b->r - 2, fill_c);

        uint16_t tc;
        if (disabled) tc = c_dim;
        else if (selected) tc = (v->finish == WATCH_FINISH_STEALTH) ? rgb565_sw(232, 236, 244) : rgb565_sw(10, 10, 12);
        else tc = rgb565_sw(238, 238, 244);
        draw_text_spaced(fb, b->x + b->w / 2, b->y + (b->h - 7) / 2, b->label, 1, 1, tc);
    }

    draw_text_spaced(fb, WATCH_CX, 376, "TAP OUTSIDE TO CLOSE", 1, 1, c_dim);
}

// ============================================================================
// Public Frame Entry Point
// ============================================================================

void watch_dial_render(const watch_view_t *v, uint16_t *fb) {
    init_tone_lut();

    watch_finish_t fin = v->finish;
    if ((int)fin < 0 || fin >= WATCH_FINISH_COUNT) fin = WATCH_FINISH_GOLD;
    const pbr_material_t *m = &kMaterials[fin];

    if (v->drawer_open) {
        draw_drawer(v, fb, m);
        return;
    }

    // 1. Pure pitch-black AMOLED lacquer dial (#000000 = 0 mA OLED draw!)
    memset(fb, 0, (size_t)WATCH_W * WATCH_H * sizeof(uint16_t));

    int ox = v->awake ? 0 : v->shift_x;
    int oy = v->awake ? 0 : v->shift_y;
    float cx = (float)(WATCH_CX + ox);
    float cy = (float)(WATCH_CY + oy);

    float dim = v->awake ? 1.0f : 0.85f;
    float lx = v->awake ? clampf(v->light_x, -1.0f, 1.0f) : -0.35f;
    float ly = v->awake ? clampf(v->light_y, -1.0f, 1.0f) : -0.45f;

    // 2. Smooth 4x-Lanczos curved bottom-rim signature: "SWISS   MOVADO   MADE"
    if (v->awake && !v->eco_8col_active) {
        draw_baked_signature(fb, ox, oy, m);

        uint16_t c_sig = rgb565_sw(m->sig_r, m->sig_g, m->sig_b);
        if (v->syncing_ntp) {
            draw_text_spaced(fb, (int)cx, (int)cy + 126, "SYNCING TIME...", 1, 2, c_sig);
        } else if (v->show_finish_toast) {
            int pw = 156, ph = 26;
            int px = (int)cx - pw / 2, py = (int)cy + 114;
            fill_round_rect_fast(fb, px, py, pw, ph, 13, rgb565_sw(m->sig_r / 2, m->sig_g / 2, m->sig_b / 2));
            fill_round_rect_fast(fb, px + 1, py + 1, pw - 2, ph - 2, 12, rgb565_sw(14, 15, 18));
            draw_text_spaced(fb, (int)cx, py + 9, m->name, 1, 2,
                             rgb565_sw(m->ui_hi_r > 165 ? m->ui_hi_r : 178,
                                       m->ui_hi_g > 165 ? m->ui_hi_g : 182,
                                       m->ui_hi_b > 165 ? m->ui_hi_b : 190));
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

    // 3. The Iconic 12 o'clock Concave Spun-Metal Museum Sun Dot
    draw_museum_sun_dot(fb, cx, cy - 166.0f, 22.0f, m, (int)fin, lx, ly, v->eco_8col_active, dim);

    // 4. Exact hand angles (clockwise from 12 o'clock)
    float sec_f  = v->awake ? ((float)v->sec + clampf(v->subsec, 0.0f, 0.999f)) : 0.0f;
    float min_f  = (float)(v->min % 60) + (sec_f / 60.0f);
    float hour_f = (float)(v->hour % 12) + (min_f / 60.0f);

    float ang_hour = hour_f * (2.0f * (float)M_PI / 12.0f);
    float ang_min  = min_f  * (2.0f * (float)M_PI / 60.0f);
    float ang_sec  = sec_f  * (2.0f * (float)M_PI / 60.0f);

    // 5. Sculpted Faceted Dauphine Hour & Minute Hands (True 3D Bevel PBR!)
    draw_dauphine_hand(fb, cx, cy, ang_hour, 122.0f, 24.0f, 11.5f, m, lx, ly, v->eco_8col_active, dim);
    draw_dauphine_hand(fb, cx, cy, ang_min,  184.0f, 28.0f,  9.0f, m, lx, ly, v->eco_8col_active, dim);

    // 6. Whisper-Thin Sweep Second Hand (Awake Only!)
    if (v->awake && !v->eco_8col_active) {
        draw_second_hand(fb, cx, cy, ang_sec, m, lx, ly);
    }

    // 7. Turned Metallic Center Pinion Cap
    draw_center_pinion(fb, cx, cy, m, (int)fin, lx, ly, v->eco_8col_active, dim);
}
