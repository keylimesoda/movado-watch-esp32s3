#include "watch_dial.h"
#include "watch_sig_mask.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ============================================================================
// Physically-Based Horological Rendering Engine for CO5300 466x466 AMOLED
//   - Exact Conductor Fresnel (Rs, Rp) using Johnson & Christy (n, k) at
//     narrowband OLED wavelengths (630 nm Red, 532 nm Green, 465 nm Blue)
//   - Multi-bounce metallic inter-reflection (F + F^2 cavity warmth)
//   - Precomputed Multi-Mip Equirectangular HDRI Watch-Photography Studio
//     (crisp skylight softbox, black negative-fill flags, horizon band, rim strip)
//   - Oren-Nayar rough-mineral diffuse + cleaved micro-normal grain for Blackboard Slate
//   - Khronos PBR Neutral Tone Mapping (preserves true gold/rose hue, zero beige wash!)
//   - Exact IEC sRGB OETF + 4x4 Ordered Bayer RGB565 Dithering (zero OLED dark banding!)
// ============================================================================

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint16_t rgb565_sw(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t c = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((c >> 8) | (c << 8));
}

// 4x4 Ordered Bayer matrix [-0.5 .. +0.5] for sub-bit RGB565 dithering
static const int8_t kBayer4x4[4][4] = {
    { -8,  0, -6,  2 },
    {  4, -4,  6, -2 },
    { -5,  3, -7,  1 },
    {  7, -1,  5, -3 },
};

static inline uint16_t rgb565_dither_sw(float rf, float gf, float bf, int px, int py) {
    float d = (float)kBayer4x4[py & 3][px & 3] * (1.0f / 16.0f);
    // 1 LSB in 5-bit R/B is 8.0; in 6-bit G is 4.0
    int ri = (int)(rf + d * 7.5f + 0.5f);
    int gi = (int)(gf + d * 3.75f + 0.5f);
    int bi = (int)(bf + d * 7.5f + 0.5f);
    if (ri < 0) ri = 0; else if (ri > 255) ri = 255;
    if (gi < 0) gi = 0; else if (gi > 255) gi = 255;
    if (bi < 0) bi = 0; else if (bi > 255) bi = 255;
    return rgb565_sw((uint8_t)ri, (uint8_t)gi, (uint8_t)bi);
}

static inline uint16_t blend565_dither_sw(uint16_t dst_sw, float sr, float sg, float sb,
                                          float a, int px, int py) {
    if (a <= 0.004f) return dst_sw;
    if (a >= 0.996f) return rgb565_dither_sw(sr, sg, sb, px, py);
    if (dst_sw == 0) {
        return rgb565_dither_sw(sr * a, sg * a, sb * a, px, py);
    }
    uint16_t d = (uint16_t)((dst_sw >> 8) | (dst_sw << 8));
    float dr = (float)(((d >> 11) & 31) * 255 / 31);
    float dg = (float)(((d >> 5) & 63) * 255 / 63);
    float db = (float)((d & 31) * 255 / 31);
    float inv = 1.0f - a;
    return rgb565_dither_sw(dr * inv + sr * a, dg * inv + sg * a, db * inv + sb * a, px, py);
}

// Fast 1024-entry IEC 61966-2-1 sRGB OETF LUT (linear [0..1] -> float [0..255])
#define SRGB_LUT_N 1024
static float s_srgb_lut[SRGB_LUT_N];
static bool  s_srgb_ready = false;

static void init_srgb_lut(void) {
    if (s_srgb_ready) return;
    for (int i = 0; i < SRGB_LUT_N; i++) {
        float c = (float)i / (float)(SRGB_LUT_N - 1);
        float s = (c <= 0.0031308f) ? (12.92f * c)
                                    : (1.055f * powf(c, 1.0f / 2.4f) - 0.055f);
        s_srgb_lut[i] = clampf(s, 0.0f, 1.0f) * 255.0f;
    }
    s_srgb_ready = true;
}

static inline float lin_to_srgb255(float c) {
    if (c <= 0.0f) return 0.0f;
    if (c >= 1.0f) return 255.0f;
    int idx = (int)(c * (float)(SRGB_LUT_N - 1) + 0.5f);
    return s_srgb_lut[idx];
}

// Khronos PBR Neutral Tone Mapping (official 2024 jewelry/product-color spec):
// Preserves exact physical Gold / Rose Gold / Platinum chromaticity with ZERO ACES beige wash!
static inline void tonemap_khronos_srgb(float r, float g, float b,
                                        float *out_r, float *out_g, float *out_b) {
    if (r < 0.0f) r = 0.0f;
    if (g < 0.0f) g = 0.0f;
    if (b < 0.0f) b = 0.0f;

    float x = r < g ? (r < b ? r : b) : (g < b ? g : b);
    float offset = (x < 0.08f) ? (x - 6.25f * x * x) : 0.04f;
    r -= offset; g -= offset; b -= offset;
    if (r < 0.0f) r = 0.0f;
    if (g < 0.0f) g = 0.0f;
    if (b < 0.0f) b = 0.0f;

    float peak = r > g ? (r > b ? r : b) : (g > b ? g : b);
    const float start_comp = 0.78f;
    if (peak >= start_comp) {
        const float d = 1.0f - start_comp;
        float new_peak = 1.0f - (d * d) / (peak + d - start_comp);
        float scale = new_peak / peak;
        r *= scale; g *= scale; b *= scale;
        // Very gentle desaturation ONLY in extreme mirror-sun highlights (> 1.4 linear)
        const float desat = 0.14f;
        float gs = 1.0f - 1.0f / (desat * (peak - new_peak) + 1.0f);
        r = r + (new_peak - r) * gs;
        g = g + (new_peak - g) * gs;
        b = b + (new_peak - b) * gs;
    }

    *out_r = lin_to_srgb255(r);
    *out_g = lin_to_srgb255(g);
    *out_b = lin_to_srgb255(b);
}

// ============================================================================
// Precomputed Multi-Mip Equirectangular HDRI Watch-Photography Studio (64x32)
//   Mip 0: Razor-sharp mirror reflections (concave Sun Dot & mirror Dauphine facets)
//   Mip 1: Soft brushed-satin reflections
//   Mip 2: Broad ambient/cavity studio dome (used for multi-bounce F^2 gold glow!)
// ============================================================================

#define ENV_W 64
#define ENV_H 32

typedef struct { float r, g, b; } rgb3_t;

static rgb3_t s_env_mip0[ENV_H][ENV_W];
static rgb3_t s_env_mip1[ENV_H][ENV_W];
static rgb3_t s_env_mip2[ENV_H][ENV_W];
static bool   s_env_ready = false;

// Procedural luxury watch-photography light tent evaluated for unit direction (dx, dy, dz)
// Coordinate convention: +X right, +Y down (screen), +Z toward camera/ceiling!
static rgb3_t eval_watch_studio_hdri(float dx, float dy, float dz) {
    // Base dark velvet studio tent walls (black negative-fill is what makes gold/platinum POP!)
    float r = 0.045f, g = 0.045f, b = 0.050f;

    // 1. Primary Overhead Diffused Skylight Box (positioned upper-front-left, crisp edges!)
    //    This sharp skylight + dark upper-ceiling transition creates the authentic razor horizon
    //    across the concave Movado Sun Dot!
    float lx = dx + 0.18f;
    float ly = dy + 0.34f; // slightly toward 12 o'clock (-Y)
    if (dz > 0.15f) {
        // Crisp rectangular softbox with feathered 4-deg diffuser edge
        float sx = 1.0f - clampf((fabsf(lx) - 0.56f) / 0.14f, 0.0f, 1.0f);
        float sy = 1.0f - clampf((fabsf(ly) - 0.30f) / 0.12f, 0.0f, 1.0f);
        float sb = sx * sy * clampf((dz - 0.15f) / 0.20f, 0.0f, 1.0f);
        // Subtle warm D65 studio strobe (5800K)
        r += sb * 1.95f;
        g += sb * 1.88f;
        b += sb * 1.76f;
    }

    // 2. Sharp "Black Flag" Negative-Fill Card right next to skylight (upper-right)
    //    Carves dramatic dark liquid-metal contrast without swallowing needle hand tips!
    if (dz > 0.05f && dx > 0.14f && dy < 0.05f) {
        float fx = clampf((dx - 0.14f) / 0.20f, 0.0f, 1.0f);
        float fy = clampf((0.05f - dy) / 0.20f, 0.0f, 1.0f);
        float flag = fx * fy * 0.68f;
        r *= (1.0f - flag);
        g *= (1.0f - flag);
        b *= (1.0f - flag);
    }

    // 3. Crisp Lower-Front Studio Horizon Strip (gives the iconic bright lower crescent inside
    //    the concave Sun Dot and luminous reflections along the Dauphine hands!)
    if (dy > 0.06f && dy < 0.80f && dz > -0.15f) {
        float band = (1.0f - clampf((fabsf(dy - 0.42f) - 0.20f) / 0.15f, 0.0f, 1.0f))
                   * (1.0f - clampf((fabsf(dx - 0.05f) - 0.78f) / 0.22f, 0.0f, 1.0f))
                   * clampf((dz + 0.15f) / 0.30f, 0.0f, 1.0f);
        r += band * 1.55f;
        g += band * 1.51f;
        b += band * 1.46f;
    }

    // 4. Secondary Cool-Daylight Side Rim Strips (left & right wings) so tips stay sculpted
    if (fabsf(dx) > 0.28f && dz > -0.10f) {
        float side = (1.0f - clampf((fabsf(fabsf(dx) - 0.66f) - 0.22f) / 0.18f, 0.0f, 1.0f))
                   * (1.0f - clampf((fabsf(dy - 0.04f) - 0.44f) / 0.22f, 0.0f, 1.0f));
        r += side * 0.72f;
        g += side * 0.75f;
        b += side * 0.80f;
    }

    // 5. Warm Ambient Bounce Floor (subtle honey warmth in deep gold reflections)
    if (dz < 0.25f) {
        float fl = clampf((0.25f - dz) / 0.65f, 0.0f, 1.0f);
        r += fl * 0.20f;
        g += fl * 0.17f;
        b += fl * 0.13f;
    }

    return (rgb3_t){r, g, b};
}

static void blur_env_pass(const rgb3_t src[ENV_H][ENV_W], rgb3_t dst[ENV_H][ENV_W], int rad_x, int rad_y) {
    static rgb3_t tmp[ENV_H][ENV_W];
    // Horizontal wrap-around box/tent blur
    for (int y = 0; y < ENV_H; y++) {
        for (int x = 0; x < ENV_W; x++) {
            float sr = 0, sg = 0, sb = 0, sw = 0;
            for (int k = -rad_x; k <= rad_x; k++) {
                float w = (float)(rad_x + 1 - abs(k));
                int xx = (x + k + ENV_W * 4) % ENV_W;
                sr += src[y][xx].r * w;
                sg += src[y][xx].g * w;
                sb += src[y][xx].b * w;
                sw += w;
            }
            tmp[y][x] = (rgb3_t){sr / sw, sg / sw, sb / sw};
        }
    }
    // Vertical clamped tent blur
    for (int y = 0; y < ENV_H; y++) {
        for (int x = 0; x < ENV_W; x++) {
            float sr = 0, sg = 0, sb = 0, sw = 0;
            for (int k = -rad_y; k <= rad_y; k++) {
                float w = (float)(rad_y + 1 - abs(k));
                int yy = y + k;
                if (yy < 0) yy = 0;
                if (yy >= ENV_H) yy = ENV_H - 1;
                sr += tmp[yy][x].r * w;
                sg += tmp[yy][x].g * w;
                sb += tmp[yy][x].b * w;
                sw += w;
            }
            dst[y][x] = (rgb3_t){sr / sw, sg / sw, sb / sw};
        }
    }
}

static void init_studio_hdri(void) {
    if (s_env_ready) return;
    init_srgb_lut();
    // Place equirectangular poles along +Y / -Y so the +Z camera hemisphere sits cleanly
    // across the distortion-free equator (ZERO polar seam pinch inside the Sun Dot!)
    for (int y = 0; y < ENV_H; y++) {
        float v = ((float)y + 0.5f) / (float)ENV_H;
        float theta = v * (float)M_PI; // 0 = -Y (12 o'clock), pi = +Y (6 o'clock)
        float st = sinf(theta), ct = cosf(theta);
        for (int x = 0; x < ENV_W; x++) {
            float u = ((float)x + 0.5f) / (float)ENV_W;
            float phi = (u - 0.5f) * 2.0f * (float)M_PI; // 0 = +Z (camera)
            float dx = st * sinf(phi);
            float dy = -ct;
            float dz = st * cosf(phi);
            s_env_mip0[y][x] = eval_watch_studio_hdri(dx, dy, dz);
        }
    }
    // Mip 1: satin blur (~18 deg)
    blur_env_pass(s_env_mip0, s_env_mip1, 3, 2);
    // Mip 2: broad diffuse/cavity studio bounce (~45 deg)
    blur_env_pass(s_env_mip1, s_env_mip2, 7, 4);
    s_env_ready = true;
}

static inline rgb3_t sample_env_bilinear(const rgb3_t env[ENV_H][ENV_W], float dx, float dy, float dz) {
    float inv = 1.0f / sqrtf(dx * dx + dy * dy + dz * dz + 1e-8f);
    dx *= inv; dy *= inv; dz *= inv;
    float theta = acosf(clampf(-dy, -1.0f, 1.0f)); // 0..pi along -Y..+Y
    float phi   = atan2f(dx, dz);                  // -pi..pi, 0 at +Z
    float fx = (phi * (0.5f / (float)M_PI) + 0.5f) * (float)ENV_W - 0.5f;
    float fy = (theta * (1.0f / (float)M_PI)) * (float)ENV_H - 0.5f;

    int x0 = (int)floorf(fx);
    int y0 = (int)floorf(fy);
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;

    int ix0 = (x0 % ENV_W + ENV_W) % ENV_W;
    int ix1 = (ix0 + 1) % ENV_W;
    int iy0 = y0 < 0 ? 0 : (y0 >= ENV_H ? ENV_H - 1 : y0);
    int iy1 = (iy0 + 1 >= ENV_H) ? (ENV_H - 1) : (iy0 + 1);

    const rgb3_t *c00 = &env[iy0][ix0], *c10 = &env[iy0][ix1];
    const rgb3_t *c01 = &env[iy1][ix0], *c11 = &env[iy1][ix1];
    float w00 = (1.0f - tx) * (1.0f - ty);
    float w10 = tx * (1.0f - ty);
    float w01 = (1.0f - tx) * ty;
    float w11 = tx * ty;
    return (rgb3_t){
        c00->r * w00 + c10->r * w10 + c01->r * w01 + c11->r * w11,
        c00->g * w00 + c10->g * w10 + c01->g * w01 + c11->g * w11,
        c00->b * w00 + c10->b * w10 + c01->b * w01 + c11->b * w11,
    };
}

// ============================================================================
// Exact Conductor Fresnel Equations (Johnson & Christy Optical Constants)
// Evaluated at AMOLED narrowband emitter wavelengths: 630nm (R), 532nm (G), 465nm (B)
// ============================================================================

static inline float fresnel_conductor_exact(float cos_t, float n, float k) {
    cos_t = clampf(cos_t, 0.001f, 1.0f);
    float cos2 = cos_t * cos_t;
    float sin2 = 1.0f - cos2;
    float n2 = n * n, k2 = k * k;
    float t0 = n2 - k2 - sin2;
    float a2pb2 = sqrtf(t0 * t0 + 4.0f * n2 * k2);
    float a = sqrtf(fmaxf(0.0f, 0.5f * (a2pb2 + t0)));
    float two_a_cos = 2.0f * a * cos_t;
    float rs = (a2pb2 - two_a_cos + cos2) / (a2pb2 + two_a_cos + cos2);
    float t2 = a2pb2 * cos2 + sin2 * sin2;
    float two_a_cos_sin2 = two_a_cos * sin2;
    float rp = rs * ((t2 - two_a_cos_sin2) / (t2 + two_a_cos_sin2));
    return 0.5f * (rs + rp);
}

// Fast deterministic value noise for micro-crystalline Blackboard Slate cleavage texture!
static inline float hash2f(int x, int y) {
    uint32_t h = (uint32_t)(x * 374761393 + y * 668265263);
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xFFFFu) * (1.0f / 65535.0f);
}

static float smooth_noise2d(float x, float y) {
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = hash2f(ix, iy),     b = hash2f(ix + 1, iy);
    float c = hash2f(ix, iy + 1), d = hash2f(ix + 1, iy + 1);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}

// ============================================================================
// Material Definitions (Real Optical n, k + Slate Oren-Nayar Mineral Model)
// ============================================================================

typedef struct {
    const char *name;
    bool is_slate;
    // Complex refractive index n + i*k at 630nm (R), 532nm (G), 465nm (B)
    float nr, ng, nb;
    float kr, kg, kb;
    // Direct vs multi-bounce (F^2) cavity warmth balance & roughness mip blend [0..1]
    float mip_blend;
    float cavity_f2;
    float exposure;
    // Slate mineral diffuse albedo (only when is_slate == true)
    float slate_r, slate_g, slate_b;
    // Rim signature & UI accent colors (sRGB)
    uint8_t sig_r, sig_g, sig_b;
    uint8_t ui_hi_r, ui_hi_g, ui_hi_b;
    uint8_t ui_mid_r, ui_mid_g, ui_mid_b;
    // 1-bit-calibrated Eco 8-Color RGB (channels strictly 0 or 255 for CO5300 0x39)
    uint8_t eco_r, eco_g, eco_b;
} optical_mat_t;

static const optical_mat_t kMaterials[WATCH_FINISH_COUNT] = {
    [WATCH_FINISH_GOLD] = {
        // 18K Swiss 3N Yellow Gold (Johnson & Christy Au-rich alloy at 630/532/465nm)
        // High R0(630)=0.96, rich R0(532)=0.73, steep blue absorption R0(465)=0.26 -> TRUE LIQUID GOLD!
        .name = "18K GOLD",
        .is_slate = false,
        .nr = 0.16f, .ng = 0.52f, .nb = 1.62f,
        .kr = 3.55f, .kg = 2.32f, .kb = 1.48f,
        .mip_blend = 0.20f, .cavity_f2 = 0.40f, .exposure = 1.18f,
        .sig_r = 176, .sig_g = 142, .sig_b = 64,
        .ui_hi_r = 250, .ui_hi_g = 216, .ui_hi_b = 112,
        .ui_mid_r = 205, .ui_mid_g = 158, .ui_mid_b = 48,
        .eco_r = 255, .eco_g = 255, .eco_b = 0,
    },
    [WATCH_FINISH_PLATINUM] = {
        // Pt 950 Swiss Platinum (Johnson & Christy Pt at 630/532/465nm)
        // Dense, weighty, slightly warm liquid-mercury neutral (~66% reflectance, NOT tinny blue chrome!)
        .name = "PLATINUM 950",
        .is_slate = false,
        .nr = 2.33f, .ng = 2.06f, .nb = 1.88f,
        .kr = 4.15f, .kg = 3.59f, .kb = 3.24f,
        .mip_blend = 0.14f, .cavity_f2 = 0.18f, .exposure = 1.48f,
        .sig_r = 156, .sig_g = 154, .sig_b = 149,
        .ui_hi_r = 236, .ui_hi_g = 234, .ui_hi_b = 228,
        .ui_mid_r = 176, .ui_mid_g = 174, .ui_mid_b = 168,
        .eco_r = 255, .eco_g = 255, .eco_b = 255,
    },
    [WATCH_FINISH_ROSE] = {
        // 18K 5N Swiss Rose Gold (75% Au, 22% Cu, 3% Ag at 630/532/465nm)
        // Copper shifts the green absorption edge redward -> unmistakable warm Swiss rose-copper glow!
        .name = "5N ROSE GOLD",
        .is_slate = false,
        .nr = 0.20f, .ng = 0.94f, .nb = 1.48f,
        .kr = 3.50f, .kg = 2.18f, .kb = 1.72f,
        .mip_blend = 0.18f, .cavity_f2 = 0.35f, .exposure = 1.20f,
        .sig_r = 180, .sig_g = 122, .sig_b = 96,
        .ui_hi_r = 250, .ui_hi_g = 196, .ui_hi_b = 166,
        .ui_mid_r = 204, .ui_mid_g = 128, .ui_mid_b = 98,
        .eco_r = 255, .eco_g = 255, .eco_b = 0,
    },
    [WATCH_FINISH_STEALTH] = {
        // Real Welsh/Pennsylvania Matte Blackboard Slate (Oren-Nayar mineral + dielectric n=1.56)
        // Dark matte charcoal-slate body with organic cleaved stone grain, ZERO plastic shine!
        .name = "BLACK SLATE",
        .is_slate = true,
        .nr = 1.56f, .ng = 1.56f, .nb = 1.58f,
        .kr = 0.0f,  .kg = 0.0f,  .kb = 0.0f,
        .mip_blend = 0.85f, .cavity_f2 = 0.0f, .exposure = 1.00f,
        .slate_r = 0.023f, .slate_g = 0.025f, .slate_b = 0.0285f,
        .sig_r = 144, .sig_g = 148, .sig_b = 156,
        .ui_hi_r = 126, .ui_hi_g = 132, .ui_hi_b = 146,
        .ui_mid_r = 40, .ui_mid_g = 43, .ui_mid_b = 52,
        .eco_r = 0, .eco_g = 255, .eco_b = 255,
    },
};

// Rotate a reflection/direction vector by live wrist IMU tilt (lx, ly) into the studio room
static inline void rotate_by_imu(float vx, float vy, float vz, float lx, float ly,
                                 float *ox, float *oy, float *oz) {
    // Small-angle exact orthonormal yaw/pitch rotation from wrist tilt
    float ay = lx * 0.65f;
    float ax = ly * 0.65f;
    float cy = cosf(ay), sy = sinf(ay);
    float cx = cosf(ax), sx = sinf(ax);
    // Rotate around Y (tilt left/right)
    float x1 =  vx * cy + vz * sy;
    float y1 =  vy;
    float z1 = -vx * sy + vz * cy;
    // Rotate around X (tilt up/down)
    *ox = x1;
    *oy = y1 * cx - z1 * sx;
    *oz = y1 * sx + z1 * cx;
}

// Evaluate full physically-based surface radiance (linear RGB -> Khronos PBR Neutral sRGB 0..255)
static void shade_physical_surface(float nx, float ny, float nz,
                                   float wx, float wy,
                                   float lx, float ly,
                                   const optical_mat_t *m, float dim,
                                   float roughness_override,
                                   float *out_r, float *out_g, float *out_b) {
    float ndv = clampf(nz, 0.04f, 1.0f);

    if (m->is_slate) {
        // ---- REAL BLACKBOARD SLATE: Cleaved-Mineral Micro-Normal + Oren-Nayar Rough Diffuse ----
        // Multi-scale metamorphic stone cleavage texture (fine horizontal strata + mineral grain)
        float n1 = smooth_noise2d(wx * 0.22f, wy * 0.55f);
        float n2 = smooth_noise2d(wx * 0.65f + 13.7f, wy * 0.65f + 7.3f);
        float n3 = smooth_noise2d(wx * 1.45f + 31.1f, wy * 1.45f + 19.4f);
        float grain = (n1 * 0.45f + n2 * 0.35f + n3 * 0.20f) - 0.5f; // -0.5..+0.5
        float gx = (smooth_noise2d(wx * 0.72f + 1.0f, wy * 0.72f) - smooth_noise2d(wx * 0.72f - 1.0f, wy * 0.72f));
        float gy = (smooth_noise2d(wx * 0.72f, wy * 0.72f + 1.0f) - smooth_noise2d(wx * 0.72f, wy * 0.72f - 1.0f));

        // Perturb surface normal by microscopic stone cleavage
        float pnx = nx + gx * 0.22f;
        float pny = ny + gy * 0.26f;
        float pnz = fmaxf(0.18f, nz);
        float pinv = 1.0f / sqrtf(pnx * pnx + pny * pny + pnz * pnz);
        pnx *= pinv; pny *= pinv; pnz *= pinv;

        // Oren-Nayar rough mineral diffuse (sigma = 0.65 rad -> A=0.73, B=0.25):
        // Flat, velvety chalky slate shading with ZERO glossy plastic dome hotspot!
        float kx = -lx * 0.55f - 0.15f;
        float ky = -ly * 0.55f - 0.35f;
        float kz = 0.92f;
        float kinv = 1.0f / sqrtf(kx * kx + ky * ky + kz * kz);
        kx *= kinv; ky *= kinv; kz *= kinv;

        float ndl = clampf(pnx * kx + pny * ky + pnz * kz, 0.0f, 1.0f);
        float ndv_p = clampf(pnz, 0.05f, 1.0f);
        float theta_i = acosf(ndl);
        float theta_r = acosf(ndv_p);
        float alpha_on = theta_i > theta_r ? theta_i : theta_r;
        float beta_on  = theta_i < theta_r ? theta_i : theta_r;
        float on_term = 0.73f + 0.25f * sinf(alpha_on) * tanf(fminf(beta_on, 1.25f));
        // Broad studio diffuse irradiance + gentle key
        float diff_e = (0.42f + 1.15f * ndl * on_term) * (1.0f + grain * 0.34f);

        // Restrained dielectric grazing micro-sheen ONLY (sampled from heavily blurred Mip 2!)
        float rx = 2.0f * ndv_p * pnx;
        float ry = 2.0f * ndv_p * pny;
        float rz = 2.0f * ndv_p * pnz - 1.0f;
        float erx, ery, erz;
        rotate_by_imu(rx, ry, rz, lx, ly, &erx, &ery, &erz);
        rgb3_t env_soft = sample_env_bilinear(s_env_mip2, erx, ery, erz);
        // Dielectric Fresnel (n=1.56 -> F0=0.048, muted heavily by matte roughness)
        float f_slate = fresnel_conductor_exact(ndv_p, m->nr, 0.0f) * 0.32f;

        float lr = (m->slate_r * diff_e + f_slate * env_soft.r * 0.42f) * dim;
        float lg = (m->slate_g * diff_e + f_slate * env_soft.g * 0.43f) * dim;
        float lb = (m->slate_b * diff_e + f_slate * env_soft.b * 0.46f) * dim;
        tonemap_khronos_srgb(lr, lg, lb, out_r, out_g, out_b);
        return;
    }

    // ---- PRECIOUS METALS: Exact Conductor Fresnel (n, k) + Multi-Mip Studio HDRI + F^2 Cavity ----
    float rx = 2.0f * ndv * nx;
    float ry = 2.0f * ndv * ny;
    float rz = 2.0f * ndv * nz - 1.0f;
    float erx, ery, erz;
    rotate_by_imu(rx, ry, rz, lx, ly, &erx, &ery, &erz);

    // Blend sharp Mirror Mip 0 with Satin Mip 1 based on finish/surface roughness
    float mb = (roughness_override >= 0.0f) ? roughness_override : m->mip_blend;
    rgb3_t e0 = sample_env_bilinear(s_env_mip0, erx, ery, erz);
    rgb3_t e1 = sample_env_bilinear(s_env_mip1, erx, ery, erz);
    rgb3_t e2 = sample_env_bilinear(s_env_mip2, erx, ery, erz);

    float env_r = e0.r * (1.0f - mb) + e1.r * mb;
    float env_g = e0.g * (1.0f - mb) + e1.g * mb;
    float env_b = e0.b * (1.0f - mb) + e1.b * mb;

    // Exact physical Fresnel reflectance at OLED red/green/blue wavelengths!
    float fr = fresnel_conductor_exact(ndv, m->nr, m->kr);
    float fg = fresnel_conductor_exact(ndv, m->ng, m->kg);
    float fb = fresnel_conductor_exact(ndv, m->nb, m->kb);

    // Single-bounce sharp studio reflection + double-bounce F^2 metallic depth (makes Gold truly GOLD!)
    float cf2 = m->cavity_f2;
    float c1  = 1.0f - cf2 * 0.45f;
    float lr = (fr * env_r * c1 + (fr * fr) * e2.r * cf2) * m->exposure * dim;
    float lg = (fg * env_g * c1 + (fg * fg) * e2.g * cf2) * m->exposure * dim;
    float lb = (fb * env_b * c1 + (fb * fb) * e2.b * cf2) * m->exposure * dim;

    tonemap_khronos_srgb(lr, lg, lb, out_r, out_g, out_b);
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
// 1. Pre-Baked 4x Lanczos Curved Rim Signature ("SWISS   MOVADO   MADE")
// ============================================================================

static void draw_baked_signature(uint16_t *fb, int ox, int oy, const optical_mat_t *m) {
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
            float af = (float)a * (1.0f / 255.0f);
            row[px] = rgb565_dither_sw((float)sr * af, (float)sg * af, (float)sb * af, px, py);
        }
    }
}

// ============================================================================
// 2. Iconic 12 o'clock Concave Museum Sun Dot (Real HDRI Mirror Dish / Slate!)
//    Exact 1.75" proportion: r = 25.5 px @ cy - 177 px
// ============================================================================

#define SUN_SPR_SZ 58
static uint16_t s_sun_spr[SUN_SPR_SZ * SUN_SPR_SZ];
static bool     s_sun_valid = false;
static int      s_sun_fin = -1;
static float    s_sun_lx = 99.0f, s_sun_ly = 99.0f, s_sun_dim = -1.0f;

static void draw_museum_sun_dot(uint16_t *fb, float cx, float cy, float rad,
                                const optical_mat_t *m, int fin_id, float lx, float ly,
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
        fabsf(s_sun_lx - lx) > 0.018f || fabsf(s_sun_ly - ly) > 0.018f) {
        s_sun_valid = true;
        s_sun_fin = fin_id;
        s_sun_lx = lx;
        s_sun_ly = ly;
        s_sun_dim = dim;

        float half = (float)SUN_SPR_SZ * 0.5f;
        int ox = (int)(cx - half), oy = (int)(cy - half);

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
                // Smooth mirror-polished concave dish curvature:
                // Because the dish is concave, its normal points inward (-dx, -dy),
                // genuinely reflecting the sharp room skylight & dark ceiling horizon!
                float slope = -0.60f * (u * (0.72f + 0.28f * u));
                float inv_d = (d > 1e-4f) ? (1.0f / d) : 0.0f;
                float nx = dx * inv_d * slope;
                float ny = dy * inv_d * slope;
                float nz = sqrtf(fmaxf(0.14f, 1.0f - nx * nx - ny * ny));

                // Mirror-crisp roughness (0.06) on precious-metal dishes -> crisp real-room reflection!
                float r_ov = m->is_slate ? 0.90f : 0.07f;
                float sr, sg, sb;
                shade_physical_surface(nx, ny, nz, dx, dy, lx, ly, m, dim, r_ov, &sr, &sg, &sb);

                // Subtle machined hairline rim catchlight on Black Slate so the disc reads cleanly
                if (m->is_slate && u > 0.90f) {
                    float rim = (u - 0.90f) / 0.10f;
                    float lit = clampf(0.55f - 0.45f * (dy / rad), 0.15f, 1.0f);
                    sr += rim * lit * 16.0f;
                    sg += rim * lit * 17.5f;
                    sb += rim * lit * 20.0f;
                }

                s_sun_spr[j * SUN_SPR_SZ + i] = rgb565_dither_sw(sr * cov, sg * cov, sb * cov, ox + i, oy + j);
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
// 3. Pure Two-Plane Dauphine Hands (Spatial HDRI Sweep + Slate Mineral Grain!)
//    Evaluates 4 spatial HDRI anchor points along each facet (tail, mid, tip)
//    so real studio reflections sweep smoothly down the length of each blade!
// ============================================================================

static void draw_dauphine_hand(uint16_t *fb, float cx, float cy, float angle_rad,
                               float len, float tail, float half_w,
                               const optical_mat_t *m, float lx, float ly,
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

    // For precious metals, precompute a 5-point spatial reflection ramp along each facet
    // (models finite-distance room parallax across the 184px blade at 35+ FPS!)
    const float bevel_s = 0.56f;
    const float bevel_c = 0.828f;
    float l_ramp[5][3], r_ramp[5][3];
    if (!m->is_slate) {
        for (int k = 0; k < 5; k++) {
            // u_s in [0..1] from tail to tip -> subtle +-0.18 rad parallax shift into the studio HDRI
            float u_s = (float)k * 0.25f;
            float par = (u_s - 0.35f) * 0.22f;
            float nlx = -rx * bevel_s + fx * par;
            float nly = -ry * bevel_s + fy * par;
            float nlz = sqrtf(fmaxf(0.15f, 1.0f - nlx * nlx - nly * nly));
            shade_physical_surface(nlx, nly, nlz, 0, 0, lx, ly, m, dim, -1.0f,
                                   &l_ramp[k][0], &l_ramp[k][1], &l_ramp[k][2]);

            float nrx =  rx * bevel_s + fx * par;
            float nry =  ry * bevel_s + fy * par;
            float nrz = sqrtf(fmaxf(0.15f, 1.0f - nrx * nrx - nry * nry));
            shade_physical_surface(nrx, nry, nrz, 0, 0, lx, ly, m, dim, -1.0f,
                                   &r_ramp[k][0], &r_ramp[k][1], &r_ramp[k][2]);
        }
    }

    float inv_n_fwd  = 1.0f / sqrtf(1.0f + (half_w / len)  * (half_w / len));
    float inv_n_back = 1.0f / sqrtf(1.0f + (half_w / tail) * (half_w / tail));
    const float tip_w = 0.55f;
    const float inv_span = 1.0f / (len + tail);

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
            float ft = clampf(0.5f + w * 1.20f, 0.0f, 1.0f);
            float sr, sg, sb;

            if (m->is_slate) {
                // True per-pixel cleaved blackboard slate mineral grain on both Dauphine facets!
                float side = (ft * 2.0f - 1.0f) * bevel_s;
                float nx = rx * side, ny = ry * side, nz = bevel_c;
                shade_physical_surface(nx, ny, nz, s * 0.85f, w * 1.2f, lx, ly, m, dim, -1.0f, &sr, &sg, &sb);
            } else {
                // Smoothly interpolate spatial HDRI reflection ramp along the length of each plane!
                float u_s = clampf((s + tail) * inv_span, 0.0f, 0.999f) * 4.0f;
                int k0 = (int)u_s;
                float tk = u_s - (float)k0;
                int k1 = k0 + 1;
                float lr0 = l_ramp[k0][0] + (l_ramp[k1][0] - l_ramp[k0][0]) * tk;
                float lg0 = l_ramp[k0][1] + (l_ramp[k1][1] - l_ramp[k0][1]) * tk;
                float lb0 = l_ramp[k0][2] + (l_ramp[k1][2] - l_ramp[k0][2]) * tk;
                float rr0 = r_ramp[k0][0] + (r_ramp[k1][0] - r_ramp[k0][0]) * tk;
                float rg0 = r_ramp[k0][1] + (r_ramp[k1][1] - r_ramp[k0][1]) * tk;
                float rb0 = r_ramp[k0][2] + (r_ramp[k1][2] - r_ramp[k0][2]) * tk;

                sr = lr0 + (rr0 - lr0) * ft;
                sg = lg0 + (rg0 - lg0) * ft;
                sb = lb0 + (rb0 - lb0) * ft;
            }

            row[x] = blend565_dither_sw(row[x], sr, sg, sb, cov, x, y);
        }
    }
}

// ============================================================================
// 4. Whisper-Thin Sweep Second Hand (Awake Only!)
// ============================================================================

static void draw_second_hand(uint16_t *fb, float cx, float cy, float angle_rad,
                             const optical_mat_t *m, float lx, float ly) {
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

    float sr, sg, sb;
    shade_physical_surface(rx * 0.25f, ry * 0.25f, 0.968f, 0, 0, lx, ly, m, 0.92f, 0.35f, &sr, &sg, &sb);

    for (int y = y0; y <= y1; y++) {
        uint16_t *row = fb + y * WATCH_W;
        float dy = (float)y - cy;
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float s = dx * fx + dy * fy;
            if (s < -tail - 1.5f || s > len + 1.5f) continue;
            float aw = fabsf(dx * rx + dy * ry);
            float hw = (s < 0.0f) ? 1.25f : (1.05f - 0.45f * (s / len));
            float sd = aw - hw;
            if (s > len) sd = fmaxf(sd, s - len);
            if (s < -tail) sd = fmaxf(sd, -tail - s);
            if (sd < 0.75f) {
                float cov = clampf(0.5f - sd, 0.0f, 1.0f);
                row[x] = blend565_dither_sw(row[x], sr, sg, sb, cov * 0.94f, x, y);
            }
        }
    }
}

// ============================================================================
// 5. Minimal Flush Center Pinion (4.2 px -> lets sharp Dauphine star-tails shine!)
// ============================================================================

static void draw_center_pinion(uint16_t *fb, float cx, float cy, const optical_mat_t *m,
                               int fin_id, float lx, float ly, bool eco_8col, float dim) {
    const float rad = 4.2f;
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
            if (d < 1.6f) {
                float jc = clampf(1.6f - d, 0.0f, 1.0f);
                if (fin_id == WATCH_FINISH_STEALTH) {
                    row[x] = blend565_dither_sw(row[x], 116.0f * dim, 120.0f * dim, 128.0f * dim, jc, x, y);
                } else {
                    row[x] = blend565_dither_sw(row[x], 22.0f, 20.0f, 18.0f, jc, x, y);
                }
            } else {
                float nx = (dx / rad) * 0.55f, ny = (dy / rad) * 0.55f;
                float nz = sqrtf(fmaxf(0.18f, 1.0f - nx * nx - ny * ny));
                float sr, sg, sb;
                shade_physical_surface(nx, ny, nz, dx, dy, lx, ly, m, dim, 0.20f, &sr, &sg, &sb);
                row[x] = blend565_dither_sw(row[x], sr, sg, sb, cov, x, y);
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

static void draw_drawer(const watch_view_t *v, uint16_t *fb, const optical_mat_t *m) {
    memset(fb, 0, (size_t)WATCH_W * WATCH_H * sizeof(uint16_t));

    uint16_t c_acc = rgb565_sw(m->ui_hi_r, m->ui_hi_g, m->ui_hi_b);
    uint16_t c_lbl = rgb565_sw(148, 146, 152);
    uint16_t c_dim = rgb565_sw(96, 94, 102);

    static const char *kDays[7] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
    int wd = (v->wday >= 0 && v->wday < 7) ? v->wday : 0;
    char hdr[40];
    if (v->battery_pct >= 0.0f) {
        snprintf(hdr, sizeof(hdr), "%s %02d  %02d:%02d  %d%%%s",
                 kDays[wd], v->mday, v->hour, v->min, (int)(v->battery_pct + 0.5f), v->usb_in ? "+" : "");
    } else {
        snprintf(hdr, sizeof(hdr), "%s %02d  %02d:%02d", kDays[wd], v->mday, v->hour, v->min);
    }
    draw_text_spaced(fb, WATCH_CX, 48, hdr, 2, 0, c_acc);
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

    draw_text_spaced(fb, WATCH_CX, 376, "SWIPE DOWN OR TAP OUTSIDE", 1, 1, c_dim);
}

// ============================================================================
// Public Frame Entry Point
// ============================================================================

void watch_dial_render(const watch_view_t *v, uint16_t *fb) {
    init_studio_hdri();

    watch_finish_t fin = v->finish;
    if ((int)fin < 0 || fin >= WATCH_FINISH_COUNT) fin = WATCH_FINISH_GOLD;
    const optical_mat_t *m = &kMaterials[fin];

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
    float ly = v->awake ? clampf(v->light_y, -1.0f, 1.0f) : -0.40f;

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

    // 3. The Iconic 12 o'clock Concave Museum Sun Dot (25.5 px @ cy - 177 px)
    draw_museum_sun_dot(fb, cx, cy - 177.0f, 25.5f, m, (int)fin, lx, ly, v->eco_8col_active, dim);

    // 4. Exact hand angles (clockwise from 12 o'clock)
    float sec_f  = v->awake ? ((float)v->sec + clampf(v->subsec, 0.0f, 0.999f)) : 0.0f;
    float min_f  = (float)(v->min % 60) + (sec_f / 60.0f);
    float hour_f = (float)(v->hour % 12) + (min_f / 60.0f);

    float ang_hour = hour_f * (2.0f * (float)M_PI / 12.0f);
    float ang_min  = min_f  * (2.0f * (float)M_PI / 60.0f);
    float ang_sec  = sec_f  * (2.0f * (float)M_PI / 60.0f);

    // 5. Pure Two-Plane Dauphine Hour & Minute Hands (Spatial HDRI + Cleaved Slate!)
    draw_dauphine_hand(fb, cx, cy, ang_hour, 126.0f, 26.0f, 10.6f, m, lx, ly, v->eco_8col_active, dim);
    draw_dauphine_hand(fb, cx, cy, ang_min,  184.0f, 27.0f,  8.6f, m, lx, ly, v->eco_8col_active, dim);

    // 6. Whisper-Thin Sweep Second Hand (Awake Only!)
    if (v->awake && !v->eco_8col_active) {
        draw_second_hand(fb, cx, cy, ang_sec, m, lx, ly);
    }

    // 7. Minimal Flush Center Pin
    draw_center_pinion(fb, cx, cy, m, (int)fin, lx, ly, v->eco_8col_active, dim);
}
