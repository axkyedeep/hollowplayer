/* Audio analysis + the animations. Portable C (no PSP calls). */
#ifndef VIZ_H
#define VIZ_H
#include <stdint.h>
#include "gfx.h"

#define NUM_ANIMS  11
#define NUM_THEMES 6
#define NUM_BGS    6         /* Off, 4 Hollow Knight backgrounds, Cycle per track */
#define BG_CYCLE   5
#define HOLLOW_THEME 5       /* the "Hollow" look: serif letters, ornaments (see ui.c) */
#define HOLLOW_ANIM  6       /* "Mistwalk", the first painted scene */
#define BG_ANIM      9       /* "Spores", ambient motes over the background image */
#define SETTINGS_MAGIC_PREV3 0x52504C37
#define SETTINGS_MAGIC_PREV  0x52504C36   /* settings files of the previous versions are upgraded once */
#define SETTINGS_MAGIC_PREV2 0x52504C35
#define MAX_BANDS  32
#define FFT_N      512

typedef struct {
    const char *name;
    uint32_t bg, c1, c2, c3, text, dim;   /* c1..c3 = accent gradient (low to high), dim = secondary text */
    uint32_t acc;                         /* accent for labels, the artist, the progress bar, cover brackets */
    int light;                            /* 1 = paper-like theme (dark ink on a light page) */
    int plain;                            /* 1 = soft vertical gradient instead of the grid */
} Theme;

typedef struct {
    int magic;
    int anim;        /* 0..NUM_ANIMS-1 */
    int theme;       /* 0..NUM_THEMES-1 */
    int sens;        /* 1..10 */
    int speed;       /* 1..9 */
    int bars32;      /* 0 = 16 bars, 1 = 32 bars */
    int glow;        /* soft glow behind the animation */
    int autocycle;   /* switch animation every ~20 s */
    int shuffle;
    int repeat;      /* 0 off, 1 all, 2 one */
    int cpu333;      /* 1 = 333 MHz, 0 = 222 MHz */
    int keepawake;
    int volume;      /* unused: volume is set with the PSP's own keys */
    int cover;       /* 0 off, 1 colour, 2 themed (palette-mapped) */
    int eq;          /* sound preset, 0..EQ_PRESETS-1 (0 = normal) */
    int spatial;     /* 16D sound: 0 off, 1 slow, 2 normal, 3 fast (see spatial.h) */
    int info;        /* show the playback statistics box */
    int bg;          /* 0 off, 1..4 background image, 5 cycle per track */
    int bg_bright;   /* 0 soft, 1 balanced, 2 vivid */
} Settings;

typedef struct {
    float bands[MAX_BANDS];
    float peaks[MAX_BANDS];
    float level;     /* 0..1 overall loudness */
    float bass;      /* 0..1 */
    float beat;      /* 1.0 on a detected beat, decays */
    int   wave[128]; /* -32768..32767 oscilloscope samples */
} VizState;

extern const Theme  viz_themes[NUM_THEMES];
extern const char  *viz_anim_names[NUM_ANIMS];
extern const char  *viz_bg_names[NUM_BGS];
extern const char  *viz_bg_bright_names[3];
extern VizState     viz;

void settings_defaults(Settings *s);
void settings_clamp(Settings *s);

void viz_init(void);
void viz_set_hud(int hud);
void viz_bg_next_track(void);
/* Feed the most recent FFT_N mono samples (or NULL for silence). */
void viz_analyze(const int16_t *mono, const Settings *s);
/* Draw the selected animation full-screen into gfx_fb. */
void viz_draw(const Settings *s);
void viz_draw_mode(const Settings *s, int draw_anim);   /* draw_anim 0: page and cover only */
/* page background with the faint grid; the whole screen, or only the rows y0..y1-1 */
void viz_backdrop(const Settings *s);
void viz_backdrop_rows(const Settings *s, int y0, int y1);
/* the cover (or a placeholder) as a sharp 128 x 128 picture at x, y */
void viz_cover(const Settings *s, int x, int y);

#endif
