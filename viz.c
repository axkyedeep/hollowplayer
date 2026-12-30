#include <math.h>
#include <string.h>
#include "viz.h"
#include "bgs.h"
#include "eq.h"
#include "spatial.h"
#include "cover.h"

#define SETTINGS_MAGIC 0x52504C39

const Theme viz_themes[NUM_THEMES] = {
    /* name       background        accent low         accent mid         accent high        text               secondary text     accent (labels)    light  plain */
    { "Hollow",   RGB(7,9,14),      RGB(46,66,98),     RGB(132,174,210),  RGB(232,244,255),  RGB(222,230,238),  RGB(98,112,130),   RGB(150,198,228),  0,     1 },
};

const char *viz_anim_names[NUM_ANIMS] = { "Spores", "Clean" };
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

/* ---------------- backdrop & backgrounds ---------------- */

static float tm;                               /* animation clock */

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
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

/* Hollow page colour (or selected wallpaper with readability scrim), cached and copied for every frame */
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
        uint32_t scrim = gfx_mix(t->bg, RGB(0, 0, 0), 96);
        int center_a = bright == 2 ? 0 : (bright == 1 ? 32 : 96);
        int hud_a = 216;
        int menu_a = bright == 2 ? 184 : (bright == 1 ? 208 : 226);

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
        for (int y = 0; y < SCR_H; y++) {
            uint32_t *row = bg_cache + y * BUF_STRIDE;
            uint32_t c = gfx_mix(gfx_mix(t->bg, RGB(0, 0, 0), 90), gfx_mix(t->bg, t->c1, 50), y * 256 / (SCR_H - 1));
            float dy = (y - 150.0f) * (1.0f / 150.0f);
            for (int x = 0; x < BUF_STRIDE; x++) {
                float dx = (x - 240.0f) * (1.0f / 270.0f);
                float q = dx * dx + dy * dy * 0.8f;
                int dark = q > 1.0f ? 150 : (int)(q * q * 150.0f);
                row[x] = gfx_mix(c, RGB(0, 0, 0), dark);
            }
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
    uint32_t c_glow = img_idx >= 0 ? bg_c1[img_idx] : t->c2;
    uint32_t c_core = img_idx >= 0 ? bg_c2[img_idx] : t->c3;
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
    uint32_t base = gfx_mix(t->bg, t->c2, 34), w = t->c2;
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

/* the cover in the main view, with an ornate Hollow frame that swells on the beat */
static void draw_cover_tile(const Theme *t, const Settings *s)
{
    const int x = 26, y = 54, size = 128;
    int p = (int)(viz.beat * 2.0f);
    viz_cover(s, x, y);
    gfx_frame_ornate(x - 7 - p, y - 7 - p, size + 14 + 2 * p, size + 14 + 2 * p,
                     gfx_mix(t->bg, t->acc, 140 + (int)(viz.beat * 100.0f)));
}

void viz_draw(const Settings *s) { viz_draw_mode(s, 1); }

/* draw_anim = 0: only the page and the cover (the lyrics view puts text where the animation would be) */
void viz_draw_mode(const Settings *s, int draw_anim)
{
    const Theme *t = &viz_themes[s->theme];

    bg_cur_set = s;
    tm += s->speed * 0.2f * (0.6f + viz.level * 1.6f);
    if (!draw_anim) {
        viz_backdrop(s);
        if (s->cover) draw_cover_tile(t, s);
        return;
    }
    if (s->anim == 0) anim_spores(t, s);
    else              anim_clean(t, s);
    if (s->cover) draw_cover_tile(t, s);
}
