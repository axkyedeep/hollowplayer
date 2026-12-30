#include <math.h>
#include <string.h>
#include "viz.h"
#include "scenes.h"
#include "bgs.h"
#include "eq.h"
#include "spatial.h"
#include "cover.h"

#define SETTINGS_MAGIC 0x52504C38

const Theme viz_themes[NUM_THEMES] = {
    /* name       background        accent low         accent mid         accent high        text               secondary text     accent (labels)    light */
    { "Amber",    RGB(11,11,10),    RGB(140,92,38),    RGB(214,168,98),   RGB(255,224,160),  RGB(232,230,223),  RGB(128,125,116),  RGB(214,168,98),   0, 0 },
    { "Paper",    RGB(232,228,216), RGB(44,42,36),     RGB(206,62,46),    RGB(240,132,52),   RGB(24,23,18),     RGB(118,114,100),  RGB(206,62,46),    1, 0 },
    { "Phosphor", RGB(6,11,8),      RGB(24,110,64),    RGB(74,222,128),   RGB(196,255,206),  RGB(214,238,222),  RGB(100,132,110),  RGB(74,222,128),   0, 0 },
    { "Ice",      RGB(7,10,15),     RGB(30,96,170),    RGB(92,192,238),   RGB(204,242,255),  RGB(224,236,246),  RGB(106,128,150),  RGB(92,192,238),   0, 0 },
    { "Coral",    RGB(14,9,10),     RGB(156,52,72),    RGB(240,118,112),  RGB(255,214,170),  RGB(244,232,228),  RGB(140,118,116),  RGB(240,118,112),  0, 0 },
    { "Hollow",   RGB(7,9,14),      RGB(46,66,98),     RGB(132,174,210),  RGB(232,244,255),  RGB(222,230,238),  RGB(98,112,130),   RGB(150,198,228),  0, 1 },
};

const char *viz_anim_names[NUM_ANIMS] = {
    "Bars", "Prism", "Drift", "Aurora", "Radial", "Cavern", "Mistwalk", "Glowmoss", "Rainfall", "Spores", "Clean"
};
const char *viz_bg_names[NUM_BGS] = {
    "Off", "Tramway", "Mantis Lords", "Greenpath", "Fog Canyon", "Cycle"
};
const char *viz_bg_bright_names[3] = { "Soft", "Balanced", "Vivid" };

VizState viz;

void settings_defaults(Settings *s)
{
    s->magic = SETTINGS_MAGIC;
    s->anim = BG_ANIM; s->theme = HOLLOW_THEME; s->sens = 5; s->speed = 5;
    s->bars32 = 1; s->glow = 1; s->autocycle = 0;
    s->shuffle = 0; s->repeat = 1; s->cpu333 = 1; s->keepawake = 1;
    s->volume = 100; s->cover = 1; s->eq = 0; s->spatial = 0; s->info = 0;
    s->bg = BG_CYCLE; s->bg_bright = 1;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

void settings_clamp(Settings *s)
{
    s->anim = clampi(s->anim, 0, NUM_ANIMS - 1);
    s->theme = clampi(s->theme, 0, NUM_THEMES - 1);
    s->sens = clampi(s->sens, 1, 10);
    s->speed = clampi(s->speed, 1, 9);
    s->bars32 = !!s->bars32; s->glow = !!s->glow; s->autocycle = !!s->autocycle;
    s->shuffle = !!s->shuffle; s->repeat = clampi(s->repeat, 0, 2);
    s->cpu333 = !!s->cpu333; s->keepawake = !!s->keepawake;
    s->volume = clampi(s->volume, 0, 100);
    s->cover = clampi(s->cover, 0, 2);
    s->eq = clampi(s->eq, 0, EQ_PRESETS - 1);
    s->spatial = clampi(s->spatial, 0, SP_MODES - 1);
    s->info = !!s->info;
    s->bg = clampi(s->bg, 0, NUM_BGS - 1);
    s->bg_bright = clampi(s->bg_bright, 0, 2);
}

/* ---------------- analysis ---------------- */

static float win[FFT_N], cs[FFT_N / 2], sn[FFT_N / 2];
static uint16_t rev[FFT_N];
static int edges16[17], edges32[33];
static uint32_t rng = 2463534242u;

static float frand(void)
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (rng & 0xFFFFFF) / 16777216.0f;
}

static void make_edges(int n, int *e)
{
    int prev = 0;
    for (int i = 0; i <= n; i++) {
        int v = (int)(powf(230.0f, (float)i / n) + 0.5f);
        if (v <= prev) v = prev + 1;
        e[i] = prev = v;
    }
    e[n] = 256;
}

void viz_init(void)
{
    for (int i = 0; i < FFT_N; i++) {
        win[i] = 0.5f - 0.5f * cosf(6.2831853f * i / (FFT_N - 1));
        int r = 0;
        for (int b = 0, x = i; b < 9; b++, x >>= 1) r = (r << 1) | (x & 1);
        rev[i] = (uint16_t)r;
    }
    for (int k = 0; k < FFT_N / 2; k++) {
        cs[k] = cosf(6.2831853f * k / FFT_N);
        sn[k] = -sinf(6.2831853f * k / FFT_N);
    }
    make_edges(16, edges16);
    make_edges(32, edges32);
    memset(&viz, 0, sizeof viz);
}

static void fft(float *re, float *im)
{
    for (int i = 0; i < FFT_N; i++) {
        int j = rev[i];
        if (j > i) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= FFT_N; len <<= 1) {
        int half = len >> 1, step = FFT_N / len;
        for (int i = 0; i < FFT_N; i += len) {
            for (int k = 0; k < half; k++) {
                float wr = cs[k * step], wi = sn[k * step];
                int a = i + k, b = a + half;
                float tr = re[b] * wr - im[b] * wi;
                float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr;        im[a] += ti;
            }
        }
    }
}

static float db01(float mag, float floor_db, float range_db)
{
    return clampf((20.0f * log10f(mag + 1e-6f) - floor_db) / range_db, 0.0f, 1.0f);
}

void viz_analyze(const int16_t *mono, const Settings *s)
{
    static float re[FFT_N], im[FFT_N], mag[FFT_N / 2];
    static int hold[MAX_BANDS], cooldown;
    static float bass_avg;
    int nb = s->bars32 ? 32 : 16;
    const int *e = s->bars32 ? edges32 : edges16;
    float sensf = 0.55f + s->sens * 0.15f;

    if (!mono) {
        for (int i = 0; i < MAX_BANDS; i++) {
            viz.bands[i] *= 0.85f; viz.peaks[i] *= 0.9f;
        }
        viz.level *= 0.9f; viz.bass *= 0.9f; viz.beat *= 0.8f;
        memset(viz.wave, 0, sizeof viz.wave);
        return;
    }

    float sum = 0.0f;
    for (int i = 0; i < FFT_N; i++) {
        float x = mono[i] / 32768.0f;
        sum += x * x;
        re[i] = x * win[i];
        im[i] = 0.0f;
    }
    fft(re, im);
    for (int k = 1; k < FFT_N / 2; k++)
        mag[k] = sqrtf(re[k] * re[k] + im[k] * im[k]) * (4.0f / FFT_N);

    for (int b = 0; b < nb; b++) {
        float m = 0.0f;
        for (int k = e[b]; k < e[b + 1] && k < FFT_N / 2; k++)
            if (mag[k] > m) m = mag[k];
        float tilt = 14.0f * b / (nb - 1);               /* lift the treble */
        float v = clampf((20.0f * log10f(m + 1e-6f) + 74.0f + tilt) / 58.0f, 0.0f, 1.0f);
        v = clampf(v * sensf, 0.0f, 1.0f);
        if (v >= viz.bands[b]) viz.bands[b] = v;
        else viz.bands[b] = viz.bands[b] > 0.045f ? viz.bands[b] - 0.045f : 0.0f;
        if (viz.bands[b] >= viz.peaks[b]) { viz.peaks[b] = viz.bands[b]; hold[b] = 10; }
        else if (hold[b] > 0) hold[b]--;
        else viz.peaks[b] = viz.peaks[b] > 0.025f ? viz.peaks[b] - 0.025f : 0.0f;
    }

    float lv = clampf(db01(sqrtf(sum / FFT_N), -52.0f, 44.0f) * sensf, 0.0f, 1.0f);
    viz.level = lv > viz.level ? lv : viz.level * 0.88f + lv * 0.12f;

    float bm = 0.0f;
    for (int k = 1; k <= 4; k++) if (mag[k] > bm) bm = mag[k];
    float bv = clampf(db01(bm, -62.0f, 46.0f) * sensf, 0.0f, 1.0f);
    viz.bass = bv > viz.bass ? bv : viz.bass * 0.85f + bv * 0.15f;

    viz.beat *= 0.84f;
    if (cooldown > 0) cooldown--;
    if (bv > bass_avg * 1.35f + 0.05f && bv > 0.35f && cooldown == 0) { viz.beat = 1.0f; cooldown = 7; }
    bass_avg = bass_avg * 0.93f + bv * 0.07f;

    int t = 0;
    for (int i = 0; i < 128; i++) if (mono[i] < 0 && mono[i + 1] >= 0) { t = i; break; }
    for (int j = 0; j < 128; j++) viz.wave[j] = mono[t + j * 3];
}

/* ---------------- animations ---------------- */

static uint32_t canvas[BUF_STRIDE * SCR_H];   /* the animation is drawn here, then copied to the screen */
static float tm;                               /* animation clock */
static unsigned frames;                        /* counts drawn frames (lets an animation notice it was away) */

static uint32_t grad(const Theme *t, float x)
{
    x = clampf(x, 0.0f, 1.0f);
    if (x < 0.5f) return gfx_mix(t->c1, t->c2, (int)(x * 512.0f));
    return gfx_mix(t->c2, t->c3, (int)((x - 0.5f) * 512.0f));
}

/* one pixel mixed towards another, a = 0..256 */
static inline uint32_t mixpx(uint32_t d, uint32_t s, uint32_t a)
{
    uint32_t b = 256u - a;
    uint32_t rb = ((d & 0x00FF00FFu) * b + (s & 0x00FF00FFu) * a) >> 8;
    uint32_t g  = ((d & 0x0000FF00u) * b + (s & 0x0000FF00u) * a) >> 8;
    return 0xFF000000u | (rb & 0x00FF00FFu) | (g & 0x0000FF00u);
}

enum { BG_MODE_MENU = 0, BG_MODE_PLAYER = 1, BG_MODE_CLEAN = 2 };

/* flat page colour (or selected wallpaper with readability scrim), cached and copied for every frame */
static uint32_t bg_cache[BUF_STRIDE * SCR_H];
static int bg_theme = -1, bg_img_cur = -2, bg_bright_cur = -1, bg_mode_cur = -1;
static int bg_cycle_idx = 0, bg_hud = 1;
static const Settings *bg_cur_set;

void viz_set_hud(int hud) { bg_hud = !!hud; }
void viz_bg_next_track(void) { bg_cycle_idx = (bg_cycle_idx + 1) % BG_COUNT; }

static int active_bg_idx(const Settings *s)
{
    if (!s || s->bg <= 0) return -1;
    if (s->bg <= BG_COUNT) return s->bg - 1;
    return bg_cycle_idx % BG_COUNT;
}

static uint32_t unpack_rgb565(uint16_t v)
{
    uint32_t r = (v >> 11) & 31u, g = (v >> 5) & 63u, b = v & 31u;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

static int smooth_lerp(int a, int b, int num, int den)
{
    float u = (float)num / (float)den;
    u = u * u * (3.0f - 2.0f * u);
    return (int)(a + (b - a) * u + 0.5f);
}

static void bg_ensure(int idx, const Settings *s, int mode)
{
    int img_idx = active_bg_idx(s);
    int bright = s ? s->bg_bright : 1;
    if (idx == bg_theme && img_idx == bg_img_cur && bright == bg_bright_cur && mode == bg_mode_cur) return;

    const Theme *t = &viz_themes[idx];
    if (img_idx >= 0) {
        const uint16_t *src = bg_imgs[img_idx];
        uint32_t scrim = t->light ? t->bg : gfx_mix(t->bg, RGB(0, 0, 0), 96);
        int center_a = t->light
            ? (bright == 2 ? 48 : (bright == 1 ? 92 : 148))
            : (bright == 2 ? 0 : (bright == 1 ? 32 : 96));
        int hud_a = t->light ? 232 : 216;
        int menu_a = t->light ? 218 : (bright == 2 ? 184 : (bright == 1 ? 208 : 226));

        for (int y = 0; y < SCR_H; y++) {
            uint32_t *row = bg_cache + y * BUF_STRIDE;
            const uint16_t *srow = src + y * BG_W;
            int row_a = center_a;
            if (mode == BG_MODE_CLEAN) {
                row_a = 0;
            } else if (mode == BG_MODE_PLAYER) {
                if (y < 24) row_a = hud_a;
                else if (y < 44) row_a = smooth_lerp(hud_a, center_a, y - 24, 20);
                else if (y < 186) row_a = center_a;
                else if (y < 208) row_a = smooth_lerp(center_a, hud_a, y - 186, 22);
                else row_a = hud_a;
            } else {
                row_a = menu_a;
            }

            if (mode == BG_MODE_MENU) {
                float dy = (y - SCR_H * 0.5f) * (1.0f / (SCR_H * 0.5f));
                for (int x = 0; x < SCR_W; x++) {
                    float dx = (x - SCR_W * 0.5f) * (1.0f / (SCR_W * 0.5f));
                    int vig = (int)((dx * dx + dy * dy) * 18.0f);
                    int a = row_a + vig;
                    if (a > 242) a = 242;
                    row[x] = mixpx(unpack_rgb565(srow[x]), scrim, (uint32_t)a);
                }
            } else if (row_a <= 0) {
                for (int x = 0; x < SCR_W; x++) row[x] = unpack_rgb565(srow[x]);
            } else {
                for (int x = 0; x < SCR_W; x++) row[x] = mixpx(unpack_rgb565(srow[x]), scrim, (uint32_t)row_a);
            }
            for (int x = SCR_W; x < BUF_STRIDE; x++) row[x] = t->bg;
        }
    } else {
        uint32_t line = gfx_mix(t->bg, t->text, t->light ? 22 : 12);
        for (int y = 0; y < SCR_H; y++) {
            uint32_t *row = bg_cache + y * BUF_STRIDE;
            if (t->plain) {                                          /* no grid: a faint glow low in the middle, darker corners */
                uint32_t c = gfx_mix(gfx_mix(t->bg, RGB(0, 0, 0), 90), gfx_mix(t->bg, t->c1, 50), y * 256 / (SCR_H - 1));
                float dy = (y - 150.0f) * (1.0f / 150.0f);
                for (int x = 0; x < BUF_STRIDE; x++) {
                    float dx = (x - 240.0f) * (1.0f / 270.0f);
                    float q = dx * dx + dy * dy * 0.8f;
                    int dark = q > 1.0f ? 150 : (int)(q * q * 150.0f);       /* 0 in the middle .. 150 at the edge */
                    row[x] = gfx_mix(c, RGB(0, 0, 0), dark);
                }
                continue;
            }
            for (int x = 0; x < BUF_STRIDE; x++) row[x] = (x < SCR_W && (x % 24 == 0 || y % 24 == 0)) ? line : t->bg;
        }
    }
    bg_theme = idx;
    bg_img_cur = img_idx;
    bg_bright_cur = bright;
    bg_mode_cur = mode;
}

static void backdrop(const Theme *t)
{
    bg_ensure((int)(t - viz_themes), bg_cur_set, bg_hud ? BG_MODE_PLAYER : BG_MODE_CLEAN);
    memcpy(gfx_fb, bg_cache, sizeof bg_cache);
}

void viz_backdrop(const Settings *s)
{
    bg_cur_set = s;
    bg_ensure(s->theme, s, BG_MODE_MENU);
    memcpy(gfx_fb, bg_cache, sizeof bg_cache);
}

void viz_backdrop_rows(const Settings *s, int y0, int y1)
{
    bg_cur_set = s;
    bg_ensure(s->theme, s, bg_mode_cur < 0 ? BG_MODE_PLAYER : bg_mode_cur);
    if (y0 < 0) y0 = 0;
    if (y1 > SCR_H) y1 = SCR_H;
    if (y1 > y0) memcpy(gfx_fb + y0 * BUF_STRIDE, bg_cache + y0 * BUF_STRIDE, (size_t)(y1 - y0) * BUF_STRIDE * sizeof(uint32_t));
}

/* ---- Bars: rounded gradient bars with soft glow, mirrored reflection and floating peak caps ---- */

/* one bar rising from `base`: h rows tall, rounded top, colour follows the height */
static void draw_bar(const Theme *t, int x, int base, int w, int h, int maxh)
{
    float rf = w * 0.5f;
    for (int k = 0; k < h; k++) {
        int y = base - 1 - k, top = h - 1 - k;
        uint32_t c = grad(t, (float)k / (float)maxh);
        if (top < rf) {                                          /* inside the rounded cap */
            float dy = rf - (top + 0.5f), hw = sqrtf(rf * rf - dy * dy), left = rf - hw;
            int li = (int)left, a = (int)((1.0f - (left - li)) * 256.0f);
            gfx_blend_px(x + li, y, c, a);
            gfx_blend_px(x + w - 1 - li, y, c, a);
            if (w - 2 * (li + 1) > 0) gfx_rect(x + li + 1, y, w - 2 * (li + 1), 1, c);
        } else {
            gfx_rect(x, y, w, 1, c);
        }
    }
}

static void anim_bars(const Theme *t, const Settings *s)
{
    const int base = 178, maxh = 134;
    int nb = s->bars32 ? 32 : 16;
    int x0 = s->cover ? 172 : 24, total = s->cover ? 284 : 432;
    int slot = total / nb, bw = slot * 2 / 3;
    x0 += (total - slot * nb) / 2 + (slot - bw) / 2;
    backdrop(t);
    for (int i = 0; i < nb; i++) {
        int x = x0 + i * slot;
        int h = 3 + (int)(viz.bands[i] * (maxh - 3));
        if (s->glow) {
            uint32_t g = grad(t, viz.bands[i]);
            gfx_rrect(x - 5, base - h - 5, bw + 10, h + 10, 8, g, g, 16 + (int)(viz.beat * 10.0f));
            int rh = h / 3 < 44 ? h / 3 : 44;                      /* reflection, fading out downwards */
            for (int k = 0; k < rh; k++)
                gfx_blend_rect(x, base + 1 + k, bw, 1, grad(t, (float)(h - 1 - k * 3 > 0 ? h - 1 - k * 3 : 0) / maxh),
                               70 * (rh - k) * (rh - k) / (rh * rh));
        }
        draw_bar(t, x, base, bw, h, maxh);
        int ph = 3 + (int)(viz.peaks[i] * (maxh - 3));
        if (ph > h + 5) gfx_rrect(x, base - ph - 4, bw, 3, 1, t->text, t->text, 215);
    }
}

/* ---- Prism: a white beam enters a glass prism and fans out into a rainbow that spreads wider on every beat ---- */

static uint32_t rainbow[64];                  /* red ... violet */
static int rainbow_ready;
#define NSPARK 32
static float sp_d[NSPARK], sp_f[NSPARK], sp_v[NSPARK];
static unsigned char sp_on[NSPARK];

static void rainbow_init(void)
{
    static const uint32_t stops[7] = { RGB(255, 56, 56), RGB(255, 150, 40), RGB(255, 228, 70), RGB(70, 230, 110),
                                       RGB(40, 200, 255), RGB(70, 110, 255), RGB(165, 90, 255) };
    for (int i = 0; i < 64; i++) {
        float u = i * 6.0f / 63.0f;
        int k = (int)u;
        if (k > 5) k = 5;
        rainbow[i] = gfx_mix(stops[k], stops[k + 1], (int)((u - k) * 256.0f));
    }
    rainbow_ready = 1;
}

static float band_at(float f, int nb)                      /* spectrum value for a colour: red = bass ... violet = treble */
{
    float x = clampf(f, 0.0f, 1.0f) * (nb - 1);
    int i = (int)x;
    int j = i + 1 < nb ? i + 1 : i;
    float fr = x - i;
    return viz.bands[i] * (1.0f - fr) + viz.bands[j] * fr;
}

static void anim_prism(const Theme *t, const Settings *s)
{
    static float flare, prev_beat;
    const int nb = s->bars32 ? 32 : 16;
    const float cx = s->cover ? 276.0f : 206.0f, cy = 104.0f, R = 52.0f;
    const uint32_t white = t->text;
    if (!rainbow_ready) rainbow_init();
    if (viz.beat > flare) flare = viz.beat; else flare *= 0.92f;           /* the flash lingers a little */
    float lev = viz.level, strength = clampf(0.55f + 0.25f * lev + 0.45f * flare, 0.0f, 1.0f);
    backdrop(t);

    /* corners of the prism, and where the beam goes in and comes out */
    const float ax = cx, ay = cy - R, bx = cx - 0.866f * R, by = cy + 0.5f * R, ccx = cx + 0.866f * R;
    const float ey = cy - 2.0f, tl = (ey - ay) / (by - ay);
    const float p1x = ax + tl * (bx - ax), p1y = ey, m = 0.12f;
    float u = (ay - p1y - m * (ax - p1x)) / (m * (ccx - ax) - (by - ay));
    const float p2x = ax + u * (ccx - ax), p2y = ay + u * (by - ay);

    if (s->glow) {                                                          /* soft halo around the glass */
        gfx_circle(cx, cy, R + 26.0f, t->c2, 9 + (int)(flare * 20.0f));
    }

    /* the white beam coming in from the left, brighter the closer it gets */
    for (int k = 0; k < 6; k++) {
        float f0 = k / 6.0f, f1 = (k + 1) / 6.0f, sx = f0 * p1x, sy = (ey + 18.0f) + (p1y - (ey + 18.0f)) * f0;
        float ex = f1 * p1x, ey2 = (ey + 18.0f) + (p1y - (ey + 18.0f)) * f1, a = (0.2f + 0.8f * f1) * strength;
        if (s->glow) {
            gfx_line_aa(sx, sy, ex, ey2, 9.0f, white, (int)(24.0f * a));
            gfx_line_aa(sx, sy, ex, ey2, 5.0f, white, (int)(60.0f * a));
        }
        gfx_line_aa(sx, sy, ex, ey2, 2.4f, white, (int)(240.0f * a));
    }

    /* the glass */
    int ga = 16 + (int)(flare * 26.0f);
    for (int y = (int)ay; y <= (int)by; y++) {
        float v = (y + 0.5f - ay) / (by - ay);
        int xl = (int)(ax + v * (bx - ax)), xr = (int)(ax + v * (ccx - ax));
        gfx_blend_rect(xl, y, xr - xl, 1, gfx_mix(white, t->c2, (int)(v * 160.0f)), ga);
    }
    gfx_line_aa(p1x, p1y, p2x, p2y, 2.0f, white, (int)(200.0f * strength));            /* light inside the glass */

    /* the rainbow: a fan whose width, length and brightness follow the music */
    const float mid = 0.255f, half = 0.16f + 0.17f * flare + 0.04f * viz.bass;          /* slopes (tan of the angle) */
    const float rlo = mid - half, rhi = mid + half, inv_range = 1.0f / (rhi - rlo);
    const float gain = clampf(0.64f + 0.28f * lev + 0.45f * flare, 0.0f, 1.2f);
    for (int x = (int)p2x; x < SCR_W; x++) {
        float dx = x + 0.5f - p2x;
        if (dx < 1.0f) continue;
        float inv = 1.0f / dx, ylo = p2y + dx * rlo, yhi = p2y + dx * rhi, ramp = dx < 14.0f ? dx * (1.0f / 14.0f) : 1.0f;
        for (int y = (int)floorf(ylo); y <= (int)ceilf(yhi); y++) {
            float cov = (y + 1.0f < yhi ? y + 1.0f : yhi) - (y > ylo ? (float)y : ylo);
            if (cov <= 0.0f) continue;
            float f = clampf(((y + 0.5f - p2y) * inv - rlo) * inv_range, 0.0f, 1.0f);
            float b = band_at(f, nb), len = 90.0f + 170.0f * b + 60.0f * flare, fall = 1.0f - dx / len;
            if (fall <= 0.0f) continue;
            int a = (int)(256.0f * cov * (0.30f + 0.70f * b) * fall * ramp * gain);
            if (a > 0) gfx_blend_px(x, y, rainbow[(int)(f * 63.0f)], a > 256 ? 256 : a);
        }
    }

    /* on the beat: each colour shows as a crisp ray, and sparks fly out along the fan */
    if (flare > 0.15f) {
        for (int i = 0; i < 7; i++) {
            float f = i / 6.0f, r = rlo + (rhi - rlo) * f, d = 70.0f + 170.0f * band_at(f, nb) + 50.0f * flare, n = 1.0f / sqrtf(1.0f + r * r);
            gfx_line_aa(p2x, p2y, p2x + d * n, p2y + d * r * n, 1.3f, rainbow[(int)(f * 63.0f)], (int)(flare * 230.0f));
        }
    }
    if (viz.beat > 0.95f && prev_beat <= 0.95f) {
        int made = 0;
        for (int i = 0; i < NSPARK && made < 9; i++)
            if (!sp_on[i]) { sp_on[i] = 1; sp_d[i] = 0.0f; sp_f[i] = frand(); sp_v[i] = 2.5f + frand() * 3.5f; made++; }
    }
    prev_beat = viz.beat;
    for (int i = 0; i < NSPARK; i++) {
        if (!sp_on[i]) continue;
        sp_d[i] += sp_v[i];
        float r = rlo + (rhi - rlo) * sp_f[i], x = p2x + sp_d[i], y = p2y + sp_d[i] * r, life = 1.0f - sp_d[i] / 230.0f;
        if (life <= 0.0f || x >= SCR_W) { sp_on[i] = 0; continue; }
        uint32_t c = rainbow[(int)(sp_f[i] * 63.0f)];
        if (s->glow) gfx_circle(x, y, 4.5f, c, (int)(40.0f * life));
        gfx_circle(x, y, 1.7f, c, (int)(255.0f * life));
    }

    /* glass edges and the bright spot where the light leaves */
    int ea = 170 + (int)(flare * 85.0f);
    gfx_line_aa(ax, ay, bx, by, 1.7f, white, ea);
    gfx_line_aa(bx, by, ccx, by, 1.7f, white, ea);
    gfx_line_aa(ccx, by, ax, ay, 1.7f, white, ea);
    gfx_circle(p2x, p2y, 2.5f + flare * 6.0f, white, 70 + (int)(flare * 170.0f));
}

/* ---- Drift: a sports car sliding down a night road (side view), tyres smoking, lights pulsing with the music ---- */

#define NSMOKE 64
#define NMARK 48
#define NBLD 14
static float sm_x[NSMOKE], sm_y[NSMOKE], sm_vx[NSMOKE], sm_vy[NSMOKE], sm_r[NSMOKE], sm_g[NSMOKE];
static int sm_age[NSMOKE], sm_life[NSMOKE];
static unsigned char sm_on[NSMOKE];
static float mk_y[NMARK], mk_w[NMARK], mk_a[NMARK];   /* where the rear tyre touched the road: height, distance travelled, how dark */
static int mk_n, mk_head;
static float bd_x[NBLD], bd_w[NBLD], bd_h[NBLD];      /* skyline behind the road */
static unsigned char bd_b[NBLD];

static void smoke_emit(float x, float y, float vx, float vy, int big)
{
    for (int i = 0; i < NSMOKE; i++) {
        if (sm_on[i]) continue;
        sm_on[i] = 1;
        sm_x[i] = x + (frand() - 0.5f) * 3.0f;  sm_y[i] = y + (frand() - 0.5f) * 3.0f;
        sm_vx[i] = vx + (frand() - 0.5f) * 0.8f; sm_vy[i] = vy + (frand() - 0.5f) * 0.5f;
        sm_r[i] = 4.5f + frand() * 2.0f + (big ? 3.0f : 0.0f);
        sm_g[i] = 0.42f + frand() * 0.26f;
        sm_age[i] = 0;
        sm_life[i] = 22 + (int)(frand() * 9.0f) + (big ? 6 : 0);
        return;
    }
}

static void bld_new(int i, float x)
{
    bd_x[i] = x; bd_w[i] = 16.0f + frand() * 20.0f; bd_h[i] = 18.0f + frand() * 48.0f;
    bd_b[i] = (unsigned char)(frand() * 31.0f);
}

/* the car is drawn in its own measures (x forward, y up, wheels touching y = 0) and placed on the screen with this */
typedef struct { float x, y, k, c, s; } CarXf;

static void car_pt(const CarXf *m, float lx, float ly, float *X, float *Y)
{
    *X = m->x + m->k * (lx * m->c + ly * m->s);
    *Y = m->y + m->k * (lx * m->s - ly * m->c);
}

static void car_part(const CarXf *m, const float *p, int n, uint32_t col, int a)
{
    float xy[32];
    if (n > 16) n = 16;
    for (int i = 0; i < n; i++) car_pt(m, p[2 * i], p[2 * i + 1], &xy[2 * i], &xy[2 * i + 1]);
    gfx_poly(xy, n, col, a);
}

static void anim_drift(const Theme *t, const Settings *s)
{
    static float flare, prev_beat, wx, spin;
    static unsigned seen;
    static int last_cover = -1;
    const float carx = s->cover ? 360.0f : 300.0f, K = 1.35f, RY = 146.0f;      /* RY: where the road starts */
    const int nb = s->bars32 ? 32 : 16;
    const uint32_t black = RGB(0, 0, 0), white = RGB(255, 255, 255), warm = RGB(255, 244, 214), red = RGB(255, 48, 60);

    if (frames - seen > 1 || last_cover != s->cover) {                       /* just switched here: start clean */
        mk_n = 0; memset(sm_on, 0, sizeof sm_on); prev_beat = 1.0f;
        for (int i = 0; i < NBLD; i++) bld_new(i, i * (SCR_W + 40.0f) / NBLD + frand() * 10.0f);
    }
    seen = frames; last_cover = s->cover;

    if (viz.beat > flare) flare = viz.beat; else flare *= 0.90f;
    float lev = viz.level, bass = viz.bass;
    float sp = 0.4f + 0.12f * s->speed;                                       /* the Speed setting: 1 slow .. 9 fast */
    float sv = (2.2f + 3.0f * lev + 2.4f * flare) * sp;                       /* how fast the road runs past, px per frame */
    wx += sv;
    spin += fminf(0.5f, (0.18f + 0.20f * lev + 0.12f * flare) * sp);
    float sway = sinf(tm * 0.045f);                                           /* the car slides a little across the lane */
    float gy = 165.0f + 4.0f * sway;
    float phi = -(0.020f + 0.045f * flare);                                   /* nose lifts on the beat */
    CarXf m = { carx, gy - flare * 1.6f, K, cosf(phi), sinf(phi) };

    mk_head = (mk_head + 1) % NMARK;
    mk_y[mk_head] = gy; mk_w[mk_head] = wx; mk_a[mk_head] = 0.25f + 0.75f * clampf(lev * 1.6f + flare, 0.0f, 1.0f);
    if (mk_n < NMARK) mk_n++;

    float rwx, rwy;
    car_pt(&m, -32.0f, 6.8f, &rwx, &rwy);                                     /* rear wheel */

    /* --- smoke: puffs from the rear tyre, left behind as the road runs past --- */
    if (lev > 0.06f) {
        smoke_emit(rwx - 4.0f, gy - 3.0f, -1.2f, -0.80f, 0);
        if (flare > 0.5f) smoke_emit(rwx - 2.0f, gy - 3.0f, -1.8f, -1.0f, 0);
    }
    if (viz.beat > 0.95f && prev_beat <= 0.95f)
        for (int k = 0; k < 3; k++) smoke_emit(rwx - 4.0f, gy - 3.0f, -2.0f, -0.8f, 1);
    prev_beat = viz.beat;
    for (int i = 0; i < NSMOKE; i++) {
        if (!sm_on[i]) continue;
        sm_x[i] += -sv + sm_vx[i]; sm_vx[i] *= 0.93f;
        sm_y[i] += sm_vy[i];       sm_vy[i] *= 0.975f;
        if (++sm_age[i] >= sm_life[i]) sm_on[i] = 0;
    }
    for (int i = 0; i < NBLD; i++) {
        bd_x[i] -= sv * 0.22f;
        if (bd_x[i] + bd_w[i] < 0.0f) bld_new(i, SCR_W + frand() * 30.0f);
    }

    backdrop(t);

    /* --- sky and skyline --- */
    if (s->glow) {
        float sr = 40.0f + bass * 6.0f;
        gfx_circle(carx - 24.0f, 96.0f, sr, t->c3, 8 + (int)(flare * 14.0f));
        gfx_circle(carx - 24.0f, 96.0f, sr * 0.68f, t->c3, 10 + (int)(flare * 16.0f));
        gfx_circle(carx - 24.0f, 96.0f, sr * 0.36f, t->c2, 14 + (int)(flare * 20.0f));
    }
    uint32_t bcol = gfx_mix(t->bg, t->c1, 46), bedge = gfx_mix(bcol, t->c2, 90);
    for (int i = 0; i < NBLD; i++) {
        float h = bd_h[i] * (0.65f + 0.55f * viz.bands[bd_b[i]]);              /* the buildings dance with the music */
        int x = (int)bd_x[i], y = (int)(RY - h);
        gfx_rect(x, y, (int)bd_w[i], (int)(RY - y), bcol);
        gfx_rect(x, y, (int)bd_w[i], 1, bedge);
    }

    /* --- road: neon edge that follows the spectrum, lane marks running past, tyre marks --- */
    uint32_t asph = gfx_mix(t->bg, t->text, 26);
    gfx_rect(0, (int)RY, SCR_W, 46, asph);
    gfx_rect(0, 190, SCR_W, 2, gfx_mix(asph, t->text, 60));
    for (int i = 0; i < nb; i++) {
        float v = viz.bands[i * 32 / nb], x0 = i * (float)SCR_W / nb + 2.0f, x1 = (i + 1) * (float)SCR_W / nb - 2.0f;
        gfx_line_aa(x0, RY + 0.5f, x1, RY + 0.5f, 2.4f + 2.2f * v, grad(t, 0.2f + 0.8f * v), 60 + (int)(v * 195.0f));
    }
    float ofs = fmodf(wx, 46.0f);
    for (float x = -ofs; x < SCR_W; x += 46.0f) gfx_blend_rect((int)x, 154, 22, 2, t->text, 70);
    for (int j = 0; j + 1 < mk_n; j++) {
        int a = (mk_head - j + NMARK) % NMARK, b = (a - 1 + NMARK) % NMARK;
        float xa = rwx - (wx - mk_w[a]), xb = rwx - (wx - mk_w[b]);
        gfx_line_aa(xa, mk_y[a] + 1.0f, xb, mk_y[b] + 1.0f, 2.2f, black, (int)(150.0f * mk_a[a] * (1.0f - (float)j / NMARK)));
    }

    /* --- smoke --- */
    uint32_t smoke = gfx_mix(gfx_mix(t->text, t->bg, 70), t->c2, 28);
    for (int i = 0; i < NSMOKE; i++) {
        if (!sm_on[i]) continue;
        float u = (float)sm_age[i] / sm_life[i], r = sm_r[i] + sm_age[i] * sm_g[i], fade = (1.0f - u) * (1.0f - u);
        float ramp = sm_age[i] < 3 ? sm_age[i] / 3.0f : 1.0f;
        int a = (int)(112.0f * fade * ramp);
        gfx_circle(sm_x[i], sm_y[i], r, smoke, a / 2);                        /* soft edge ... */
        gfx_circle(sm_x[i], sm_y[i], r * 0.62f, smoke, a);                    /* ... denser middle */
    }

    /* --- the car --- */
    static const float body[]  = { -49,4, 49,4, 50,8, 46,12.5f, 28,16.5f, -30,17.5f, -48,15, -50,8 };
    static const float sill[]  = { -47,4, 47,4, 48,6.4f, -48,6.4f };
    static const float stripe[] = { -46,9.2f, 45,9.2f, 45,10.8f, -46,10.8f };
    static const float cabin[] = { -31,16.8f, -21,24, -3,24.8f, 14,16 };
    static const float glr[]   = { -27.5f,17.6f, -21,23.2f, -12.5f,23.8f, -12.5f,17.6f };
    static const float glf[]   = { -9.5f,17.6f, -9.5f,23.8f, -3.5f,24.0f, 10,17.6f };
    static const float door[]  = { -10.9f,6.5f, -10.1f,6.5f, -10.1f,17.5f, -10.9f,17.5f };
    static const float wing[]  = { -53,19.2f, -39,19.2f, -39,20.8f, -53,20.8f };
    static const float strut1[] = { -48.5f,15.2f, -46.5f,15.2f, -46.5f,19.4f, -48.5f,19.4f };
    static const float strut2[] = { -43,16.5f, -41,16.5f, -41,19.4f, -43,19.4f };
    static const float mirr[]  = { 8,19.5f, 12,19.5f, 12,21.8f, 9,21.8f };
    static const float lamp[]  = { 46.5f,9.2f, 50,8.2f, 50.2f,11.2f, 47,12.3f };
    static const float tail[]  = { -50.1f,8.6f, -48.7f,8.6f, -47.9f,14.4f, -49.3f,14.4f };
    uint32_t paint = gfx_mix(t->c2, black, 40);

    gfx_rrect((int)(carx - 52.0f * K), (int)(gy - 2.0f), (int)(104.0f * K), 5, 2, black, black, 100);       /* shadow on the road */
    if (s->glow) gfx_rrect((int)(carx - 46.0f * K), (int)(gy - 3.0f), (int)(92.0f * K), 5, 2, t->c2, t->c3, 30 + (int)(flare * 70.0f));   /* neon underglow */

    int beam = 24 + (int)(flare * 36.0f);                                     /* headlights, brighter on the beat */
    for (int k = 0; k < 3; k++) {                                             /* three layers fade the light out with distance */
        float len = 30.0f + 22.0f * k;
        float cone[] = { 48.5f,12, 48.5f + len,14, 48.5f + len,0, 48.5f,8 };
        car_part(&m, cone, 4, warm, beam / 3);
    }
    if (flare > 0.3f) {                                                       /* exhaust flames pop on the beat */
        float len = 6.0f + 16.0f * flare;
        float f1[] = { -50,4.8f, -50 - len,6.2f, -50,7.6f }, f2[] = { -50,5.5f, -50 - len * 0.6f,6.2f, -50,6.9f };
        car_part(&m, f1, 3, RGB(255, 140, 40), 200);
        car_part(&m, f2, 3, RGB(255, 226, 120), 230);
    }
    car_part(&m, body, 8, paint, 255);
    car_part(&m, sill, 4, black, 110);
    car_part(&m, stripe, 4, white, 190);
    car_part(&m, cabin, 4, paint, 255);
    car_part(&m, glr, 4, RGB(14, 18, 32), 240);
    car_part(&m, glf, 4, RGB(14, 18, 32), 240);
    car_part(&m, door, 4, black, 90);
    car_part(&m, strut1, 4, gfx_mix(paint, black, 110), 255);
    car_part(&m, strut2, 4, gfx_mix(paint, black, 110), 255);
    car_part(&m, wing, 4, paint, 255);
    car_part(&m, mirr, 4, paint, 255);
    car_part(&m, lamp, 4, warm, 255);
    car_part(&m, tail, 4, red, 255);

    uint32_t rim = gfx_mix(t->text, t->bg, 40);
    for (int w = 0; w < 2; w++) {                                             /* front and rear wheel */
        float wxp, wyp, a0 = spin * (w ? 0.75f : 1.0f);
        car_pt(&m, w ? 31.0f : -32.0f, 6.8f, &wxp, &wyp);
        gfx_circle(wxp, wyp, 7.4f * K, RGB(8, 8, 12), 256);                   /* wheel arch */
        gfx_circle(wxp, wyp, 6.8f * K, RGB(24, 24, 30), 256);                 /* tyre */
        gfx_circle(wxp, wyp, 4.4f * K, rim, 256);                             /* rim */
        gfx_circle(wxp, wyp, 2.3f * K, RGB(40, 42, 52), 256);
        for (int i = 0; i < 5; i++) {                                         /* spokes */
            float an = a0 + i * 1.2566371f;
            gfx_line_aa(wxp, wyp, wxp + cosf(an) * 4.2f * K, wyp + sinf(an) * 4.2f * K, 1.2f, RGB(36, 38, 48), 230);
        }
    }
    if (s->glow) {                                                            /* lights bloom on the beat */
        float bx, by;
        car_pt(&m, -51.0f, 11.5f, &bx, &by);
        gfx_circle(bx, by, 6.0f * K, red, 40 + (int)(flare * 110.0f));
        car_pt(&m, 51.0f, 10.0f, &bx, &by);
        gfx_circle(bx, by, 5.0f * K, warm, 30 + (int)(flare * 90.0f));
    }
}

/* ---- Aurora: layered, softly fading waves ---- */

static void anim_aurora(const Theme *t, const Settings *s)
{
    enum { THICK = 48, LAYERS = 3 };
    static int fall[THICK], ytop[SCR_W];
    (void)s;
    if (!fall[0]) for (int k = 0; k < THICK; k++) { int d = THICK - k; fall[k] = 256 * d * d / (THICK * THICK); }
    backdrop(t);
    float amp0 = 8.0f + viz.level * 22.0f + viz.bass * 16.0f + viz.beat * 6.0f;
    for (int L = 0; L < LAYERS; L++) {
        float ph = tm * 0.030f * (1.0f + 0.35f * L) + L * 1.7f;
        float base = 84.0f + L * 24.0f;
        uint32_t col = grad(t, 0.12f + L * 0.38f);
        int a0 = 64 + L * 20, lo = SCR_H, hi = 0;
        for (int x = 0; x < SCR_W; x++) {
            float u = x * (1.0f / SCR_W);
            float y = base + amp0 * sinf(u * (5.0f + L * 1.6f) + ph) + amp0 * 0.5f * sinf(u * (11.0f + L * 2.3f) - ph * 1.4f);
            ytop[x] = (int)y;
            if (ytop[x] < lo) lo = ytop[x];
            if (ytop[x] > hi) hi = ytop[x];
        }
        if (lo < 0) lo = 0;
        for (int y = lo; y < hi + THICK && y < SCR_H; y++) {      /* row by row: friendly to the memory cache */
            for (int x = 0; x < SCR_W; x++) {
                int k = y - ytop[x];
                if ((unsigned)k < THICK) gfx_blend_px(x, y, col, a0 * fall[k] >> 8);
            }
        }
    }
}

/* ---- Radial: a ring of bars around a pulsing centre ---- */

static void anim_radial(const Theme *t, const Settings *s)
{
    int nb = s->bars32 ? 32 : 16;
    float cx = s->cover ? 326.0f : 240.0f, cy = 100.0f;
    float r0 = 30.0f + viz.bass * 6.0f + viz.beat * 4.0f, spin = tm * 0.004f;
    backdrop(t);
    if (s->glow) {
        gfx_circle(cx, cy, r0 + 40.0f, t->c1, 9 + (int)(viz.beat * 14.0f));
        gfx_circle(cx, cy, r0 + 18.0f, t->c1, 11 + (int)(viz.beat * 14.0f));
    }
    gfx_circle(cx, cy, r0 - 8.0f, t->c2, 34 + (int)(viz.beat * 90.0f));
    gfx_ring(cx, cy, r0 - 8.0f, 1.6f, t->c3, 190);
    for (int i = 0; i < 2 * nb; i++) {
        int b = i < nb ? i : 2 * nb - 1 - i;
        float v = viz.bands[b], len = 3.0f + v * 50.0f;
        float an = -1.5707963f + spin + (i + 0.5f) * 6.2831853f / (2 * nb), ca = cosf(an), sa = sinf(an);
        uint32_t c = grad(t, 0.5f * b / (nb - 1) + 0.5f * v);
        gfx_line_aa(cx + ca * r0, cy + sa * r0, cx + ca * (r0 + len), cy + sa * (r0 + len), nb == 32 ? 2.3f : 3.6f, c, 256);
        float pk = 3.0f + viz.peaks[b] * 50.0f;
        if (pk > len + 3.0f) gfx_circle(cx + ca * (r0 + pk + 3.0f), cy + sa * (r0 + pk + 3.0f), 1.3f, t->text, 210);
    }
}

/* ---- Cavern: a dark cave. A lantern hangs in the middle, spores drift, and every band is a small light that rises ---- */

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}

static float tri_peak(float u)                                  /* 0 .. 1 .. 0 with a pointed top */
{
    u -= floorf(u);
    return 1.0f - fabsf(u * 2.0f - 1.0f);
}

/* a row of rock: stalactites hang from y_edge (down = 1) or stalagmites rise from it */
static void cave_edge(int y_edge, int down, float period, float shift, float base, float len, uint32_t col, uint32_t seed)
{
    for (int x = 0; x < SCR_W; x++) {
        float u = (x + shift) / period;
        uint32_t hsh = hash32((uint32_t)(int)floorf(u) * 2654435761u + seed);
        float k = 0.40f + 0.60f * (float)(hsh & 255) * (1.0f / 255.0f);
        float v = tri_peak(u);
        int h = (int)(base + len * k * v * v);
        if (down) gfx_rect(x, y_edge, 1, h, col);
        else      gfx_rect(x, y_edge - h, 1, h, col);
    }
}

static void anim_cavern(const Theme *t, const Settings *s)
{
    enum { AY0 = 38, AY1 = 196, NSPORE = 36, NRIP = 6 };
    static float spx[NSPORE], spy[NSPORE], spv[NSPORE], rx[NRIP], ra[NRIP];
    static int ready;
    static float last_tm, pbeat;
    static uint32_t rng = 12345u;
    int nb = s->bars32 ? 32 : 16;
    float x0 = s->cover ? 180.0f : 16.0f, x1 = s->cover ? 468.0f : 464.0f;
    float cx = (x0 + x1) * 0.5f, gy = (float)AY1 - 5.0f;
    float dt = tm - last_tm;
    if (dt < 0.0f || dt > 6.0f) dt = 1.0f;
    last_tm = tm;

    if (!ready) {                                                /* scatter the spores once */
        for (int i = 0; i < NSPORE; i++) {
            uint32_t h = hash32(i * 977u + 5u);
            spx[i] = (float)(h % SCR_W); spy[i] = AY0 + (float)((h >> 9) % (AY1 - AY0)); spv[i] = 0.25f + (float)((h >> 20) & 15) * 0.03f;
        }
        for (int i = 0; i < NRIP; i++) ra[i] = 0.0f;
        ready = 1;
    }
    backdrop(t);

    uint32_t ink = t->light ? t->text : t->c1;
    uint32_t far_c  = gfx_mix(t->bg, ink, t->light ? 40 : 70);
    uint32_t near_c = gfx_mix(t->bg, ink, t->light ? 90 : 26);
    float sway = sinf(tm * 0.021f);

    /* far rock, then the light cone, mist and lantern, then near rock in front */
    cave_edge(AY0, 1, 71.0f, 30.0f + tm * 0.05f, 8.0f, 38.0f, far_c, 11u);
    cave_edge(AY1, 0, 83.0f, 12.0f - tm * 0.04f, 5.0f, 26.0f, far_c, 23u);

    float lx = cx + sway * 5.0f, ly = (float)AY0 + 52.0f + viz.bass * 5.0f + sinf(tm * 0.017f) * 2.0f;
    {
        float cone[8] = { lx - 5.0f, ly, lx + 5.0f, ly, lx + 84.0f, gy, lx - 84.0f, gy };
        gfx_poly(cone, 4, t->c3, 7 + (int)(viz.level * 14.0f + viz.beat * 8.0f));
    }

    /* mist hugging the floor */
    for (int L = 0; L < 2; L++) {
        float ph = tm * 0.012f * (1.0f + 0.6f * L) + L * 2.1f;
        float amp = 3.0f + viz.level * 5.0f;
        uint32_t col = gfx_mix(t->c1, t->c2, 90 + L * 80);
        int a0 = 34 - L * 10;
        for (int x = 0; x < SCR_W; x += 2) {                     /* two columns at a time: soft anyway, half the work */
            float u = x * (1.0f / SCR_W);
            int top = (int)(AY1 - 30 - L * 7 + amp * sinf(u * (6.0f + 3.0f * L) + ph));
            for (int k = 0; k < 24; k++) {
                int y = top + k;
                if (y >= AY1) break;
                int a = a0 * (k < 8 ? k * 32 : (24 - k) * 16) >> 8;
                if (a > 0) gfx_blend_rect(x, y, 2, 1, col, a);
            }
        }
    }

    /* spores */
    for (int i = 0; i < NSPORE; i++) {
        spy[i] -= spv[i] * dt * 0.6f;
        spx[i] += sinf(tm * 0.03f + i) * 0.25f * dt;
        if (spy[i] < AY0) { spy[i] = AY1 - 2.0f; spx[i] = (float)(hash32((uint32_t)(tm * 7.0f) + i * 31u) % SCR_W); }
        if (spx[i] < 0.0f) spx[i] += SCR_W; else if (spx[i] >= SCR_W) spx[i] -= SCR_W;
        int tw = 50 + (int)(40.0f * (0.5f + 0.5f * sinf(tm * 0.07f + i * 1.3f))) + (int)(viz.beat * 60.0f);
        gfx_blend_px((int)spx[i], (int)spy[i], t->c3, tw > 256 ? 256 : tw);
        if (i % 4 == 0) gfx_blend_px((int)spx[i] + 1, (int)spy[i], t->c3, tw / 3);
    }

    /* a ripple on the floor for every beat */
    if (viz.beat > 0.85f && pbeat <= 0.85f) {
        rng = rng * 1664525u + 1013904223u;
        int slot = 0;
        for (int i = 1; i < NRIP; i++) if (ra[i] < ra[slot]) slot = i;
        rx[slot] = x0 + (float)((rng >> 8) % (unsigned)(x1 - x0)); ra[slot] = 1.0f;
    }
    pbeat = viz.beat;
    for (int i = 0; i < NRIP; i++) {
        if (ra[i] <= 0.0f) continue;
        float r = 3.0f + (1.0f - ra[i]) * 62.0f;
        gfx_line_aa(rx[i] - r, gy, rx[i] + r, gy, 1.3f, t->c3, (int)(ra[i] * 150.0f));
        gfx_line_aa(rx[i] - r * 0.6f, gy + 2.0f, rx[i] + r * 0.6f, gy + 2.0f, 1.0f, t->c2, (int)(ra[i] * 70.0f));
        ra[i] -= 0.028f * dt;
    }

    /* the lantern */
    gfx_line_aa(lx, (float)AY0, lx, ly - 16.0f, 1.0f, t->dim, 220);
    gfx_circle(lx, ly, 34.0f + viz.bass * 10.0f + viz.beat * 10.0f, t->c2, 9);
    gfx_circle(lx, ly, 20.0f + viz.beat * 6.0f, t->c3, 18 + (int)(viz.beat * 30.0f));
    {
        float cap[6] = { lx - 8.0f, ly - 9.0f, lx + 8.0f, ly - 9.0f, lx, ly - 17.0f };
        gfx_poly(cap, 3, t->dim, 255);
        gfx_rrect((int)lx - 6, (int)ly - 9, 12, 18, 3, t->c2, t->c3, 255);
        gfx_circle(lx, ly, 3.4f, t->text, 255);
        gfx_rect((int)lx - 7, (int)ly + 9, 14, 2, t->dim);
    }

    /* every band is a small light: louder = higher, with a fading trail behind it */
    for (int b = 0; b < nb; b++) {
        float v = viz.bands[b];
        float x = x0 + (b + 0.5f) * (x1 - x0) / nb + sinf(tm * 0.05f + b * 0.9f) * 1.5f;
        float top = gy - 6.0f - v * (gy - AY0 - 54.0f);
        float len = gy - top;
        uint32_t c = grad(t, 0.30f + 0.70f * v);
        float w = nb == 32 ? 1.0f : 1.6f;
        gfx_line_aa(x, top + len * 0.66f, x, gy, w, c, 26);
        gfx_line_aa(x, top + len * 0.33f, x, top + len * 0.66f, w, c, 52);
        gfx_line_aa(x, top, x, top + len * 0.33f, w, c, 96);
        if (s->glow) gfx_circle(x, top, nb == 32 ? 6.0f : 8.0f, c, 14 + (int)(v * 26.0f));
        gfx_circle(x, top, nb == 32 ? 1.9f : 2.6f, t->c3, 255);
        float pk = gy - 6.0f - viz.peaks[b] * (gy - AY0 - 54.0f);
        if (pk < top - 4.0f) gfx_blend_px((int)x, (int)pk, t->text, 190);
    }

    cave_edge(AY0, 1, 47.0f, 5.0f - tm * 0.09f, 3.0f, 22.0f, near_c, 37u);
    cave_edge(AY1, 0, 59.0f, 40.0f + tm * 0.08f, 2.0f, 16.0f, near_c, 53u);
}

/* ---------------- painted scenes: Mistwalk, Glowmoss, Rainfall ----------------
 * Each scene is four pictures (see scenes.h): three that scroll at different speeds (far, middle, near) and a still
 * frame in front.  They are stored as 16-level masks and unpacked once.  Everything that moves is drawn on top:
 * lamp glow, fog, rain, a waterfall, light spirits and an original glowing moth. */

enum { SCY0 = 38, SCROWS = 158, SC_NDROP = 64, SC_NRIP = 10, SC_NTRAIL = 12 };

typedef struct { uint16_t x; uint8_t len, lvl; } ScRun;   /* a stretch of equal-strength pixels in one row */
enum { SC_RUNCAP = 30000, SC_FRUNCAP = 2048 };
static ScRun    sc_run[3][SC_RUNCAP];            /* the scrolling pictures as runs; every row is listed twice over so a window never has to wrap */
static ScRun    sc_frun[SC_FRUNCAP];             /* the still frame in front */
static int      sc_rs[3][SC_H + 1], sc_frs[SC_H + 1];
static uint8_t  sc_tmp[SC_W * SC_H];
static uint32_t sc_tint[4][SC_H], sc_sky[SC_H];
static int      sc_cur = -1;
static unsigned sc_seen;
static float    sc_last_tm, sc_pbeat, sc_flash, sc_next_flash, sc_phase;
static float    sc_tx[SC_NTRAIL], sc_ty[SC_NTRAIL], sc_mx, sc_my;
static struct { float x, y, vy, len; } sc_drop[SC_NDROP];
static struct { float x, y, a; } sc_rip[SC_NRIP];

static void sc_unpack(const ScLayer *L, uint8_t *dst, int total)
{
    int n = 0;
    const uint8_t *p = L->rle, *e = p + L->len;
    memset(dst, 0, (size_t)total);
    while (p < e && n < total) {
        int t = *p++;
        if (t < 128) {
            for (int c = t + 1; c > 0 && p < e && n < total; c--) dst[n++] = *p++ & 15;
        } else if (p < e) {
            int c = t - 126, v = *p++ & 15;
            while (c-- > 0 && n < total) dst[n++] = (uint8_t)v;
        }
    }
}

/* turn the unpacked picture (rows of `w` levels, drawn `wide` columns wide: the first columns repeated) into runs */
static void sc_runs(const uint8_t *img, int w, int wide, ScRun *out, int cap, int *rs)
{
    int n = 0;
    for (int r = 0; r < SC_H; r++) {
        const uint8_t *row = img + r * w;
        rs[r] = n;
        int x = 0;
        while (x < wide) {
            int v = row[x % w];
            if (!v) { x++; continue; }
            int j = x + 1;
            while (j < wide && j - x < 255 && row[j % w] == v) j++;
            if (n < cap) { out[n].x = (uint16_t)x; out[n].len = (uint8_t)(j - x); out[n].lvl = (uint8_t)v; n++; }
            x = j;
        }
    }
    rs[SC_H] = n;
}

static void sc_load(int si)
{
    const ScScene *S = &sc_scenes[si];
    for (int l = 0; l < 3; l++) {
        sc_unpack(&S->layer[l], sc_tmp, SC_W * SC_H);
        sc_runs(sc_tmp, SC_W, SC_W + SCR_W, sc_run[l], SC_RUNCAP, sc_rs[l]);
    }
    sc_unpack(&S->layer[3], sc_tmp, SC_FW * SC_H);
    sc_runs(sc_tmp, SC_FW, SC_FW, sc_frun, SC_FRUNCAP, sc_frs);
    for (int r = 0; r < SC_H; r++) {
        int u = r * 256 / (SC_H - 1);
        sc_sky[r] = gfx_mix(S->sky_top, S->sky_bot, u);
        for (int l = 0; l < 4; l++) sc_tint[l][r] = gfx_mix(S->tint_top[l], S->tint_bot[l], u);
    }
    sc_cur = si;
}

/* lay a picture over the canvas in one flat colour per row; the window starts at column `off` of the picture */
static void sc_draw_layer(const ScRun *runs, const int *rs, int off, const uint32_t *tint)
{
    const uint32_t RB = 0x00FF00FFu, G = 0x0000FF00u;
    for (int r = 0; r < SCROWS; r++) {
        const ScRun *lo = runs + rs[r], *hi = runs + rs[r + 1], *e = hi;
        while (lo < hi) {                                        /* first run that ends after the window starts */
            const ScRun *mid = lo + (hi - lo) / 2;
            if ((int)mid->x + mid->len <= off) lo = mid + 1; else hi = mid;
        }
        uint32_t *base = canvas + (SCY0 + r) * BUF_STRIDE - off;
        uint32_t c = tint[r], crb = c & RB, cg = c & G;
        for (const ScRun *p = lo; p < e && (int)p->x < off + SCR_W; p++) {
            int x0 = p->x, x1 = p->x + p->len;
            if (x0 < off) x0 = off;
            if (x1 > off + SCR_W) x1 = off + SCR_W;
            uint32_t *q = base + x0, *qe = base + x1;
            if (p->lvl >= 15) {
                while (q < qe) *q++ = c;
            } else {
                uint32_t al = p->lvl * 17u, bl = 256u - al, srb = crb * al, sg = cg * al;
                while (q < qe) {
                    uint32_t v = *q;
                    *q++ = 0xFF000000u | ((((v & RB) * bl + srb) >> 8) & RB) | ((((v & G) * bl + sg) >> 8) & G);
                }
            }
        }
    }
}

/* a drifting band of fog across the picture: centre row, half height, strength 0..256 */
static void sc_fog(uint32_t col, int centre, int half, int amp, float ph)
{
    const uint32_t RB = 0x00FF00FFu, G = 0x0000FF00u;
    int mod[SCR_W / 8];
    for (int b = 0; b < SCR_W / 8; b++) mod[b] = 166 + (int)(90.0f * sinf(b * 0.37f + ph) * cosf(b * 0.11f - ph * 0.6f));
    uint32_t crb = col & RB, cg = col & G;
    for (int r = centre - half; r <= centre + half; r++) {
        if (r < 0 || r >= SCROWS) continue;
        int k = half - (r > centre ? r - centre : centre - r);
        int pa = amp * k / half;
        uint32_t *d = canvas + (SCY0 + r) * BUF_STRIDE;
        for (int b = 0; b < SCR_W / 8; b++, d += 8) {
            uint32_t a = (uint32_t)(pa * mod[b] >> 8);
            if (a < 3) continue;
            uint32_t bl = 256u - a, srb = crb * a, sg = cg * a;
            for (int i = 0; i < 8; i++) {
                uint32_t v = d[i];
                d[i] = 0xFF000000u | ((((v & RB) * bl + srb) >> 8) & RB) | ((((v & G) * bl + sg) >> 8) & G);
            }
        }
    }
}

/* glowing things painted into a picture: lamps, bright windows, drifting spores */
static void sc_lights(const ScScene *S, int l, int off, const Settings *s)
{
    const ScLights *Lt = &S->lights[l];
    for (int i = 0; i < Lt->n; i++) {
        int lx = Lt->lt[i][0], ly = Lt->lt[i][1], r = Lt->lt[i][2], kind = Lt->lt[i][3];
        int sx = lx - off;
        if (sx < -r) sx += SC_W;
        if (sx > SCR_W + r || sx < -r) continue;
        float y = (float)(SCY0 + ly), x = (float)sx, ph = tm * 0.09f + i * 1.9f;
        if (kind == 0) {                                         /* lamp: flickers a little, flares on the beat */
            float k = 0.78f + 0.12f * sinf(ph) + 0.05f * sinf(ph * 2.7f) + 0.36f * viz.beat + 0.12f * viz.level;
            if (s->glow) gfx_circle(x, y, r * 1.35f, S->glow, (int)(10.0f * k));
            gfx_circle(x, y, r * (0.8f + 0.2f * k), S->glow, (int)(22.0f * k));
            gfx_circle(x, y, r * 0.42f, S->glow, (int)(52.0f * k));
            gfx_circle(x, y, r * 0.17f, RGB(255, 246, 222), (int)(150.0f * k));
        } else if (kind == 1) {                                  /* window: a cool glow that breathes with the music */
            float k = 0.55f + 0.25f * sinf(ph * 0.6f) + 0.7f * viz.level + 0.35f * viz.beat + 0.9f * sc_flash;
            gfx_circle(x, y, r * (0.7f + 0.2f * k), S->glow2, (int)(20.0f * k));
        } else {                                                 /* spore: a soft dot that twinkles */
            float k = 0.5f + 0.5f * sinf(ph * 1.3f);
            float yy = y + sinf(ph) * 2.2f;
            gfx_circle(x, yy, r * (0.5f + 0.5f * k) + viz.beat * 3.0f, S->glow2, 12 + (int)(26.0f * k));
            gfx_circle(x, yy, 1.5f, RGB(236, 255, 240), 90 + (int)(150.0f * k));
        }
    }
}

/* the waterfall seen through one arch of the green cave, with a glowing pool at its foot */
static void sc_waterfall(const ScScene *S, float cx)
{
    float ytop = (float)SCY0 + 34.0f, ybot = (float)SCY0 + 122.0f, hgt = ybot - ytop;
    int top = (int)ytop, h = (int)hgt;
    float lv = viz.level, k = 0.6f + 0.6f * lv + 0.3f * viz.beat;
    int ix = (int)cx;
    gfx_circle(cx, ytop + 4.0f, 26.0f, S->glow2, (int)(10.0f * k));          /* light where the water leaves the rock */
    for (int c = -10; c <= 10; c += 2) {                                     /* the sheet of water */
        int a = (int)((14.0f + 6.0f * (10 - (c < 0 ? -c : c))) * 0.9f * k);
        gfx_blend_rect(ix + c, top, 2, h, S->glow2, a > 110 ? 110 : a);
    }
    for (int i = 0; i < 22; i++) {                                           /* bright streaks falling */
        uint32_t hh = hash32(i * 7919u + 3u);
        float sp = 1.1f + (float)((hh >> 8) & 7) * 0.12f;
        float y = ytop + fmodf((float)(hh % 997) + tm * sp * 0.9f, hgt);
        int len = 6 + (int)((hh >> 12) & 7);
        int x = ix - 9 + (int)((hh >> 16) % 19);
        if (y + len > ybot) len = (int)(ybot - y);
        if (len > 0) gfx_blend_rect(x, (int)y, 1, len, RGB(235, 255, 248), 110 + (int)(100.0f * k * 0.5f));
    }
    for (int r = 0; r < 12; r++) {                                           /* the pool: a soft ellipse of light */
        float u = r / 12.0f, w = 78.0f * sqrtf(1.0f - u * u) * (0.9f + 0.2f * lv);
        gfx_blend_rect(ix - (int)w, (int)ybot - 4 + r, (int)(2.0f * w), 1, S->glow2, (int)((28.0f - r * 1.7f) * (0.8f + 0.8f * k)));
    }
    for (int i = 0; i < 6; i++) {                                            /* ripples sliding over it */
        float x = cx + sinf(tm * 0.021f + i * 1.7f) * (22.0f + i * 7.0f);
        float y = ybot - 1.0f + (i % 3) * 3.0f;
        gfx_line_aa(x - 8.0f, y, x + 8.0f, y, 1.0f, RGB(220, 255, 240), 40 + (int)(70.0f * k * 0.5f));
    }
    gfx_circle(cx, ybot - 2.0f, 14.0f + lv * 10.0f + viz.beat * 8.0f, S->glow2, 26);   /* spray */
}

/* a light spirit: a soft bell that pulses, with trailing threads */
static void sc_spirit(const ScScene *S, float x, float y, float r, float pulse, float k, int seed, const Settings *s)
{
    float rx = r * (1.0f + 0.12f * sinf(pulse)), ry = r * (0.78f - 0.10f * sinf(pulse)), pts[18];
    if (s->glow) {
        gfx_circle(x, y + ry * 0.4f, r * 2.3f, S->glow2, (int)(7.0f * k));
        gfx_circle(x, y + ry * 0.4f, r * 1.45f, S->glow2, (int)(12.0f * k));
    }
    for (int i = 0; i < 9; i++) {
        float a = 3.14159265f * i / 8.0f;
        pts[2 * i] = x + rx * cosf(a); pts[2 * i + 1] = y - ry * sinf(a);
    }
    gfx_poly(pts, 9, S->glow2, 58 + (int)(40.0f * k));
    gfx_circle(x, y - ry * 0.35f, r * 0.34f, RGB(240, 255, 250), 70 + (int)(60.0f * k));
    gfx_line_aa(x - rx, y, x + rx, y, 1.0f, RGB(236, 255, 250), 110 + (int)(40.0f * k));
    for (int c = 0; c < 6; c++) {
        float bx = x - rx * 0.82f + rx * 1.64f * c / 5.0f, px = bx, py = y, ln = r * (0.55f + 0.14f * (c & 1));
        for (int g = 1; g <= 3; g++) {
            float nx = bx + sinf(tm * 0.075f + c * 1.1f + seed * 2.3f + g * 0.85f) * r * 0.20f * g, ny = y + ln * g;
            gfx_line_aa(px, py, nx, ny, 0.9f, S->glow2, 120 - g * 30);
            px = nx; py = ny;
        }
    }
}

/* an original moth made of light: four wings that flap, a small body, feelers and a trail of dust */
static void sc_moth(const ScScene *S, float x, float y, float tilt, float flap, float k, const Settings *s)
{
    static const float up[6][2] = { {1.5f, -3.0f}, {8.0f, -14.0f}, {19.0f, -15.0f}, {26.0f, -8.0f}, {22.0f, 0.0f}, {9.0f, 2.0f} };
    static const float lo[6][2] = { {1.5f, 0.0f}, {11.0f, 1.0f}, {17.0f, 8.0f}, {14.0f, 15.0f}, {6.0f, 12.0f}, {2.0f, 6.0f} };
    float cs_ = cosf(tilt), sn_ = sinf(tilt), sc = 0.30f + 0.70f * flap;
    uint32_t wing = gfx_mix(S->glow2, RGB(255, 255, 255), 120);
    for (int i = 0; i < SC_NTRAIL; i++) {                                    /* dust left behind */
        float f = 1.0f - (float)i / SC_NTRAIL;
        int sz = i < 4 ? 2 : 1;
        gfx_blend_rect((int)sc_tx[i], (int)sc_ty[i], sz, sz, S->glow2, (int)(30.0f + 150.0f * f * f));
    }
    if (s->glow) {
        gfx_circle(x, y, 26.0f + viz.beat * 9.0f, S->glow2, (int)(8.0f * k));
        gfx_circle(x, y, 14.0f + viz.beat * 4.0f, S->glow2, (int)(18.0f * k));
    }
    for (int side = -1; side <= 1; side += 2) {
        for (int w = 0; w < 2; w++) {
            const float (*P)[2] = w ? lo : up;
            float xy[12];
            for (int i = 0; i < 6; i++) {
                float lx = P[i][0] * sc * side, ly = P[i][1] - (1.0f - flap) * P[i][0] * 0.28f;
                xy[2 * i]     = x + lx * cs_ - ly * sn_;
                xy[2 * i + 1] = y + lx * sn_ + ly * cs_;
            }
            gfx_poly(xy, 6, wing, w ? 92 : 124);
            gfx_line_aa(xy[0], xy[1], xy[6], xy[7], 0.8f, RGB(255, 255, 255), 150);          /* the long vein */
            gfx_line_aa(xy[0], xy[1], xy[4], xy[5], 0.7f, RGB(255, 255, 255), 90);
        }
        float ax = 3.0f * side, ay = -8.0f, bx = 7.0f * side, by = -17.0f;                   /* feelers */
        gfx_line_aa(x + ax * cs_ - ay * sn_, y + ax * sn_ + ay * cs_, x + bx * cs_ - by * sn_, y + bx * sn_ + by * cs_, 0.8f, wing, 190);
    }
    gfx_line_aa(x + 0.0f * cs_ + 7.0f * sn_, y - 7.0f * cs_, x - 9.0f * sn_, y + 9.0f * cs_, 3.0f, RGB(250, 252, 255), 245);
    gfx_circle(x + 8.0f * sn_, y - 8.0f * cs_, 2.1f, RGB(255, 255, 255), 255);
}

/* one raindrop streak */
static void sc_streak(float x, float y, float len, uint32_t c, int a)
{
    gfx_line_aa(x, y, x + len * 0.16f, y + len, 0.9f, c, a);
}

static void sc_ripple_add(float x, float y)
{
    int slot = 0;
    for (int i = 1; i < SC_NRIP; i++) if (sc_rip[i].a < sc_rip[slot].a) slot = i;
    sc_rip[slot].x = x; sc_rip[slot].y = y; sc_rip[slot].a = 1.0f;
}

static void sc_reset(int si)
{
    for (int i = 0; i < SC_NDROP; i++) {
        uint32_t h = hash32(i * 2654435u + 17u);
        sc_drop[i].x = (float)(h % SCR_W);
        sc_drop[i].y = (float)SCY0 + (float)((h >> 9) % 130);
        sc_drop[i].vy = i < 36 ? 5.5f + (float)((h >> 20) & 7) * 0.25f : 9.0f + (float)((h >> 20) & 7) * 0.45f;
        sc_drop[i].len = i < 36 ? 5.0f : 10.0f + (float)((h >> 24) & 3);
    }
    for (int i = 0; i < SC_NRIP; i++) sc_rip[i].a = 0.0f;
    sc_flash = 0.0f; sc_next_flash = tm + 140.0f; sc_phase = 0.0f; sc_pbeat = 0.0f;
    sc_mx = 240.0f; sc_my = (float)SCY0 + 70.0f;
    for (int i = 0; i < SC_NTRAIL; i++) { sc_tx[i] = sc_mx; sc_ty[i] = sc_my; }
    (void)si;
}

static void sc_rain(const ScScene *S, int near_group, float dt)
{
    int i0 = near_group ? 36 : 0, i1 = near_group ? SC_NDROP : 36;
    uint32_t col = near_group ? gfx_mix(S->glow2, RGB(255, 255, 255), 80) : S->glow2;
    int a = (near_group ? 96 : 52) + (int)(viz.level * (near_group ? 70.0f : 40.0f));
    for (int i = i0; i < i1; i++) {
        sc_drop[i].y += sc_drop[i].vy * dt * 0.8f;
        sc_drop[i].x += sc_drop[i].vy * 0.16f * dt * 0.8f;
        uint32_t h = hash32(i * 31u + (uint32_t)(tm * 3.0f));
        float floor_y = near_group ? (float)(SCY0 + 138 + (int)(h % 14)) : (float)(SCY0 + 122 + (int)(h % 9));
        if (sc_drop[i].y > floor_y) {
            if (near_group || (h & 3) == 0) sc_ripple_add(sc_drop[i].x, floor_y);
            sc_drop[i].y = (float)SCY0 - (float)((h >> 8) % 40);
            sc_drop[i].x = (float)((h >> 14) % (SCR_W + 40)) - 30.0f;
        }
        if (sc_drop[i].x >= SCR_W + 4.0f) sc_drop[i].x -= SCR_W + 8.0f;
        if (sc_drop[i].y > SCY0) sc_streak(sc_drop[i].x, sc_drop[i].y, sc_drop[i].len, col, a);
    }
}

static void anim_scene(const Theme *t, const Settings *s, int si)
{
    static const int kf[3] = { 7, 16, 34 };                      /* scroll speed of the far, middle and near picture (x0.01) */
    static const int start[3][3] = { { 60, 150, 230 }, { 10, 0, 40 }, { 0, 80, 20 } };
    const ScScene *S = &sc_scenes[si];
    int nb = s->bars32 ? 32 : 16;
    float x0 = s->cover ? 180.0f : 16.0f, x1 = s->cover ? 468.0f : 464.0f;
    float gy = (float)SCY0 + 140.0f;
    float dt = tm - sc_last_tm;
    if (dt < 0.0f || dt > 6.0f) dt = 1.0f;
    sc_last_tm = tm;

    if (sc_cur != si) sc_load(si);
    if (frames - sc_seen > 1u || sc_cur != si) sc_reset(si);
    sc_seen = frames;

    bg_ensure((int)(t - viz_themes), s, bg_hud ? BG_MODE_PLAYER : BG_MODE_CLEAN); /* the page/wallpaper above and below the scene */
    memcpy(canvas, bg_cache, (size_t)SCY0 * BUF_STRIDE * sizeof(uint32_t));
    memcpy(canvas + (SCY0 + SCROWS) * BUF_STRIDE, bg_cache + (SCY0 + SCROWS) * BUF_STRIDE, (size_t)(SCR_H - SCY0 - SCROWS) * BUF_STRIDE * sizeof(uint32_t));
    int off[3];
    for (int l = 0; l < 3; l++) off[l] = (int)fmodf(tm * kf[l] * 0.01f + (float)start[si][l], (float)SC_W);

    /* sky */
    for (int r = 0; r < SCROWS; r++) {
        uint32_t c = sc_sky[r];
        if (sc_flash > 0.02f) c = gfx_mix(c, RGB(205, 224, 255), (int)(sc_flash * 70.0f));
        uint32_t *d = canvas + (SCY0 + r) * BUF_STRIDE;
        for (int x = 0; x < SCR_W; x++) d[x] = c;
    }
    if (si == 0) {                                               /* moon and stars */
        for (int i = 0; i < 26; i++) {
            uint32_t h = hash32(i * 977u + 11u);
            int tw = 60 + (int)(90.0f * (0.5f + 0.5f * sinf(tm * 0.05f + i * 2.1f)));
            gfx_blend_px((int)(h % SCR_W), SCY0 + (int)((h >> 10) % 56), RGB(220, 236, 255), tw);
        }
        float mx = 352.0f, my = (float)SCY0 + 38.0f;
        if (s->glow) { gfx_circle(mx, my, 34.0f + viz.beat * 7.0f, RGB(150, 190, 235), 14); gfx_circle(mx, my, 22.0f, RGB(170, 205, 245), 22); }
        gfx_circle(mx, my, 11.0f, RGB(222, 236, 255), 255);
        gfx_circle(mx + 3.0f, my - 2.0f, 9.0f, RGB(236, 246, 255), 255);
    }

    /* far picture */
    sc_draw_layer(sc_run[0], sc_rs[0], off[0], sc_tint[0]);
    sc_lights(S, 0, off[0], s);
    sc_fog(S->fog, 118, 22, 87 + (int)(viz.level * 30.0f), tm * 0.011f);
    if (si == 1) {                                               /* a shaft of light falling through the roof */
        float sx = 230.0f + sinf(tm * 0.006f) * 50.0f, a = 10.0f + viz.level * 16.0f + viz.beat * 8.0f;
        for (int r = 0; r < 128; r += 2) {                       /* a slanted band, widening towards the floor: two soft layers */
            float u = r / 128.0f;
            int xl = (int)(sx - 7.0f - 29.0f * u), xr = (int)(sx + 17.0f + 61.0f * u), q = (xr - xl) / 4;
            gfx_blend_rect(xl, SCY0 + r, xr - xl, 2, S->glow2, (int)(a * 0.55f));
            gfx_blend_rect(xl + q, SCY0 + r, xr - xl - 2 * q, 2, S->glow2, (int)(a * 0.65f));
        }
    }
    if (si == 2) sc_rain(S, 0, dt);

    /* middle picture; the waterfall of the green cave sits in one of its arches, so it moves with it */
    if (si == 1) {
        int wx = 288 - off[1];
        if (wx < -40) wx += SC_W;
        if (wx > -40 && wx < SCR_W + 40) sc_waterfall(S, (float)wx);
    }
    if (si == 2) {                                               /* ripples of the rain on the wet floor */
        for (int i = 0; i < SC_NRIP; i++) {
            if (sc_rip[i].a <= 0.0f) continue;
            float r = 1.5f + (1.0f - sc_rip[i].a) * 8.0f, a = sc_rip[i].a;
            gfx_line_aa(sc_rip[i].x - r, sc_rip[i].y, sc_rip[i].x + r, sc_rip[i].y, 1.0f, S->glow2, (int)(a * 150.0f));
            gfx_line_aa(sc_rip[i].x - r * 0.55f, sc_rip[i].y + 1.6f, sc_rip[i].x + r * 0.55f, sc_rip[i].y + 1.6f, 0.8f, S->glow2, (int)(a * 70.0f));
            sc_rip[i].a -= 0.075f * dt;
        }
    }
    sc_draw_layer(sc_run[1], sc_rs[1], off[1], sc_tint[1]);
    sc_lights(S, 1, off[1], s);
    sc_fog(S->fog, 126, 26, 71 + (int)(viz.level * 26.0f), tm * 0.015f + 2.0f);

    /* light spirits drift between the middle and near pictures */
    {
        int ns = si == 1 ? 3 : 2;
        for (int i = 0; i < ns; i++) {
            float sx = 100.0f + i * 150.0f + sinf(tm * 0.0065f + i * 2.4f) * 70.0f;
            float sy = (float)SCY0 + 44.0f + i * 14.0f + sinf(tm * 0.011f + i * 1.3f) * 14.0f - viz.bass * 5.0f;
            float r = si == 1 ? 6.5f + i * 1.5f : 9.0f - i * 1.5f;
            sc_spirit(S, sx, sy, r, tm * 0.075f + i * 2.0f + viz.beat * 1.2f, 0.7f + viz.level * 0.7f + viz.beat * 0.4f, i + si * 3, s);
        }
    }

    sc_draw_layer(sc_run[2], sc_rs[2], off[2], sc_tint[2]);
    sc_lights(S, 2, off[2], s);
    sc_fog(S->fog, 134, 30, 56 + (int)(viz.level * 22.0f), tm * 0.019f + 4.0f);

    /* every band is a small light that rises with its loudness */
    for (int b = 0; b < nb; b++) {
        float v = viz.bands[b];
        float x = x0 + (b + 0.5f) * (x1 - x0) / nb + sinf(tm * 0.05f + b * 0.9f) * 1.5f;
        float top = gy - 6.0f - v * (gy - SCY0 - 58.0f), len = gy - top;
        uint32_t c = gfx_mix(S->glow, S->glow2, (int)(v * 256.0f));
        float w = nb == 32 ? 1.0f : 1.5f;
        gfx_line_aa(x, top + len * 0.66f, x, gy, w, c, 20);
        gfx_line_aa(x, top + len * 0.33f, x, top + len * 0.66f, w, c, 44);
        gfx_line_aa(x, top, x, top + len * 0.33f, w, c, 84);
        if (s->glow) gfx_circle(x, top, nb == 32 ? 5.0f : 7.0f, c, 12 + (int)(v * 24.0f));
        gfx_circle(x, top, nb == 32 ? 1.7f : 2.3f, RGB(255, 252, 240), 255);
    }

    /* the moth: wings beat faster with the music; it wanders in a slow loop */
    {
        float px = sc_mx, py = sc_my;
        sc_mx = 250.0f + 150.0f * sinf(tm * 0.0075f + 1.0f) + 40.0f * sinf(tm * 0.021f);
        sc_my = (float)SCY0 + 66.0f + 26.0f * sinf(tm * 0.0165f) + 9.0f * sinf(tm * 0.043f) - viz.level * 6.0f;
        float vx = sc_mx - px, tilt = vx * 0.16f;
        if (tilt > 0.5f) tilt = 0.5f; else if (tilt < -0.5f) tilt = -0.5f;
        sc_phase += (0.55f + viz.level * 0.55f + viz.beat * 0.5f) * dt;
        (void)py;
        for (int i = SC_NTRAIL - 1; i > 0; i--) { sc_tx[i] = sc_tx[i - 1]; sc_ty[i] = sc_ty[i - 1]; }
        sc_tx[0] = sc_mx; sc_ty[0] = sc_my + 6.0f;
        sc_moth(S, sc_mx, sc_my, tilt, 0.5f + 0.5f * sinf(sc_phase), 0.8f + viz.level * 0.6f + viz.beat * 0.4f, s);
    }

    if (si == 2) {
        sc_rain(S, 1, dt);
        if (viz.beat > 0.92f && sc_pbeat <= 0.92f && tm > sc_next_flash) {      /* now and then a soft flash of lightning */
            sc_flash = 1.0f;
            sc_next_flash = tm + 200.0f + (float)(hash32((uint32_t)(tm * 5.0f)) % 200u);
        }
        sc_flash *= 0.80f;
    }
    sc_pbeat = viz.beat;

    /* the still frame */
    sc_draw_layer(sc_frun, sc_frs, 0, sc_tint[3]);

    /* soften the top and bottom edge into the page */
    for (int r = 0; r < 6; r++) {
        uint32_t a = (uint32_t)(256 - (r + 1) * 256 / 7);
        uint32_t *d0 = canvas + (SCY0 + r) * BUF_STRIDE, *b0 = bg_cache + (SCY0 + r) * BUF_STRIDE;
        uint32_t *d1 = canvas + (SCY0 + SCROWS - 1 - r) * BUF_STRIDE, *b1 = bg_cache + (SCY0 + SCROWS - 1 - r) * BUF_STRIDE;
        for (int x = 0; x < SCR_W; x++) { d0[x] = mixpx(d0[x], b0[x], a); d1[x] = mixpx(d1[x], b1[x], a); }
    }
}

/* ---- Spores: gentle drifting motes tuned to each background; Clean: pure unobstructed wallpaper ---- */

static void anim_spores(const Theme *t, const Settings *s)
{
    enum { N_SPORE = 28 };
    static float sx[N_SPORE], sy[N_SPORE], sv[N_SPORE], sp_last_tm;
    static int sp_ready;
    static const uint32_t bg_c1[BG_COUNT] = {
        RGB(255, 206, 128), /* Tramway: warm lantern gold */
        RGB(255, 190, 102), /* Mantis Lords: warm ember */
        RGB(142, 238, 178), /* Greenpath: moss glow */
        RGB(224, 168, 255)  /* Fog Canyon: lavender mist */
    };
    static const uint32_t bg_c2[BG_COUNT] = {
        RGB(255, 244, 210),
        RGB(184, 248, 224),
        RGB(226, 255, 236),
        RGB(255, 228, 252)
    };

    float dt = tm - sp_last_tm;
    if (dt < 0.0f || dt > 6.0f) dt = 1.0f;
    sp_last_tm = tm;

    if (!sp_ready) {
        for (int i = 0; i < N_SPORE; i++) {
            uint32_t h = hash32((uint32_t)i * 1931u + 29u);
            sx[i] = (float)(h % SCR_W);
            sy[i] = (float)((h >> 9) % SCR_H);
            sv[i] = 0.22f + (float)((h >> 20) & 15) * 0.025f;
        }
        sp_ready = 1;
    }

    backdrop(t);

    int img_idx = active_bg_idx(s);
    uint32_t c_glow = img_idx >= 0 ? bg_c1[img_idx] : (t->light ? t->acc : t->c2);
    uint32_t c_core = img_idx >= 0 ? bg_c2[img_idx] : (t->light ? t->text : t->c3);
    int ymin = bg_hud ? 42 : 8;
    int ymax = bg_hud ? 190 : SCR_H - 8;
    float span = (float)(ymax - ymin);

    for (int i = 0; i < N_SPORE; i++) {
        sy[i] -= sv[i] * dt * (0.45f + viz.level * 0.45f);
        sx[i] += sinf(tm * 0.028f + i * 1.37f) * 0.18f * dt;
        if (sy[i] < (float)ymin) {
            sy[i] = (float)ymax;
            sx[i] = (float)(hash32((uint32_t)(tm * 13.0f) + (uint32_t)i * 53u) % SCR_W);
        } else if (sy[i] > (float)ymax) {
            sy[i] = (float)ymin + fmodf(sy[i], span);
        }
        if (sx[i] < 0.0f) sx[i] += SCR_W;
        else if (sx[i] >= SCR_W) sx[i] -= SCR_W;

        float edge_top = (sy[i] - ymin) / 18.0f;
        float edge_bot = (ymax - sy[i]) / 18.0f;
        float ef = edge_top < edge_bot ? edge_top : edge_bot;
        if (ef > 1.0f) ef = 1.0f;
        if (ef <= 0.0f) continue;

        float pulse = 0.55f + 0.45f * sinf(tm * 0.06f + i * 1.7f) + viz.beat * 0.35f;
        if (pulse > 1.25f) pulse = 1.25f;
        int alpha = (int)((115.0f + 95.0f * pulse) * ef);
        if (alpha > 240) alpha = 240;

        if (s->glow) gfx_circle(sx[i], sy[i], 3.8f + (i % 3) * 1.1f + viz.beat * 1.5f, c_glow, alpha / 5);
        gfx_circle(sx[i], sy[i], 1.1f + (i % 2) * 0.4f, c_core, alpha);
    }
}

static void anim_clean(const Theme *t, const Settings *s)
{
    (void)s;
    backdrop(t);
}

/* ---------------- album cover tile ---------------- */

static uint32_t cover_pal[256];
static int cover_pal_theme = -1;

/* bg -> c1 -> c2 -> c3 ramp, u = 0..255 (themed cover mode) */
static uint32_t ramp(const Theme *t, int u)
{
    if (u < 85)  return gfx_mix(t->bg, t->c1, u * 3);
    if (u < 170) return gfx_mix(t->c1, t->c2, (u - 85) * 3);
    return gfx_mix(t->c2, t->c3, (u - 170) * 3);
}

/* no cover in the file: a flat tile with a music note */
static void draw_placeholder(const Theme *t, int x, int y, int size)
{
    uint32_t base = gfx_mix(t->bg, t->c2, t->light ? 50 : 34), w = t->light ? t->text : t->c2;
    for (int j = 0; j < size; j++) {
        uint32_t *row = gfx_fb + (y + j) * BUF_STRIDE + x;
        for (int i = 0; i < size; i++) row[i] = base;
    }
    float cx = x + size * 0.5f, cy = y + size * 0.5f;
    gfx_line_aa(cx - 11.5f, cy + 20.0f, cx - 11.5f, cy - 24.0f, 4.0f, w, 235);
    gfx_line_aa(cx + 24.5f, cy + 12.0f, cx + 24.5f, cy - 32.0f, 4.0f, w, 235);
    gfx_line_aa(cx - 13.5f, cy - 24.0f, cx + 26.5f, cy - 32.0f, 8.0f, w, 235);
    gfx_circle(cx - 20.0f, cy + 24.0f, 9.5f, w, 240);
    gfx_circle(cx + 16.0f, cy + 16.0f, 9.5f, w, 240);
}

void viz_cover(const Settings *s, int x, int y)
{
    const Theme *t = &viz_themes[s->theme];
    const int size = 128;
    if (!cover_ok) {
        draw_placeholder(t, x, y, size);
    } else if (t->light) {                                        /* paper: two-colour dithered print */
        static const uint8_t bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
        for (int cy = 0; cy < COVER_H; cy++) {
            uint32_t *d0 = gfx_fb + (y + cy * 2) * BUF_STRIDE + x, *d1 = d0 + BUF_STRIDE;
            for (int cx = 0; cx < COVER_W; cx++) {
                int l = ((int)cover_lum[cy * COVER_W + cx] - 128) * 5 / 4 + 128;
                uint32_t c = l * 16 / 256 > bayer[(cy & 3) * 4 + (cx & 3)] ? t->bg : t->text;
                d0[cx * 2] = d0[cx * 2 + 1] = d1[cx * 2] = d1[cx * 2 + 1] = c;
            }
        }
    } else {
        if (s->cover == 2 && cover_pal_theme != s->theme) {
            for (int i = 0; i < 256; i++) cover_pal[i] = ramp(t, i);
            cover_pal_theme = s->theme;
        }
        for (int cy = 0; cy < COVER_H; cy++) {
            uint32_t *d0 = gfx_fb + (y + cy * 2) * BUF_STRIDE + x, *d1 = d0 + BUF_STRIDE;
            for (int cx = 0; cx < COVER_W; cx++) {
                uint32_t c = s->cover == 2 ? cover_pal[cover_lum[cy * COVER_W + cx]] : cover_px[cy * COVER_W + cx];
                d0[cx * 2] = d0[cx * 2 + 1] = d1[cx * 2] = d1[cx * 2 + 1] = c;
            }
        }
    }
    uint32_t edge = gfx_mix(t->bg, t->text, 60);                  /* thin frame */
    gfx_rect(x - 1, y - 1, size + 2, 1, edge);
    gfx_rect(x - 1, y + size, size + 2, 1, edge);
    gfx_rect(x - 1, y, 1, size, edge);
    gfx_rect(x + size, y, 1, size, edge);
}

/* the cover in the animation view, with accent brackets that breathe on the beat */
static void draw_cover_tile(const Theme *t, const Settings *s)
{
    const int x = 26, y = 54, size = 128, len = 14;
    int off = 7 + (int)(viz.beat * 3.0f);
    uint32_t c = t->acc;
    viz_cover(s, x, y);
    if (t->plain) {                                               /* Hollow: an ornate frame that swells a little on the beat */
        int p = (int)(viz.beat * 2.0f);
        gfx_frame_ornate(x - 7 - p, y - 7 - p, size + 14 + 2 * p, size + 14 + 2 * p, gfx_mix(t->bg, t->acc, 140 + (int)(viz.beat * 100.0f)));
        return;
    }
    gfx_rect(x - off, y - off, len, 2, c);                        gfx_rect(x - off, y - off, 2, len, c);
    gfx_rect(x + size + off - len, y - off, len, 2, c);           gfx_rect(x + size + off - 2, y - off, 2, len, c);
    gfx_rect(x - off, y + size + off - 2, len, 2, c);             gfx_rect(x - off, y + size + off - len, 2, len, c);
    gfx_rect(x + size + off - len, y + size + off - 2, len, 2, c); gfx_rect(x + size + off - 2, y + size + off - len, 2, len, c);
}

void viz_draw(const Settings *s) { viz_draw_mode(s, 1); }

/* draw_anim = 0: only the page and the cover (the lyrics view puts text where the animation would be) */
void viz_draw_mode(const Settings *s, int draw_anim)
{
    const Theme *t = &viz_themes[s->theme];
    uint32_t *real = gfx_fb;

    bg_cur_set = s;
    tm += s->speed * 0.2f * (0.6f + viz.level * 1.6f);
    frames++;
    if (!draw_anim) {
        viz_backdrop(s);
        if (s->cover) draw_cover_tile(t, s);
        return;
    }
    gfx_fb = canvas;
    switch (s->anim) {
    case 0: anim_bars(t, s);    break;
    case 1: anim_prism(t, s);   break;
    case 2: anim_drift(t, s);   break;
    case 3: anim_aurora(t, s);  break;
    case 4: anim_radial(t, s);  break;
    case 5: anim_cavern(t, s);  break;
    case 6: case 7: case 8: anim_scene(t, s, s->anim - 6); break;
    case 9: anim_spores(t, s);  break;
    default: anim_clean(t, s);  break;
    }
    gfx_fb = real;
    memcpy(real, canvas, sizeof canvas);
    if (s->cover) draw_cover_tile(t, s);
}
