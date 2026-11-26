/* CasioSync: sends the JJY time signal through the RG35XX speaker / headphone
 * jack so a radio-controlled clock can set itself outside Japan. The time is
 * your local time from the internet. LCD look inspired by classic digital
 * clocks (no brand logos). 640x480, Anbernic buttons. */
#define _GNU_SOURCE
#include <SDL.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "jjy.h"
#include "timesrc.h"
#include "ui.h"

/* ------------------------------------------------------------------ colours */
#define K_BODY    0xFFD6D7D3u /* silver case */
#define K_BODY2   0xFFC4C5C1u
#define K_FACE    0xFF101214u /* black faceplate */
#define K_BLUE    0xFF2E8FD0u
#define K_AMBER   0xFFE8B04Au
#define K_RED     0xFFE0304Au
#define K_WHITE   0xFFF2F2EEu
#define K_LCD     0xFF838A80u /* LCD glass, dim so the orange light looks like it glows */
#define K_LCD2    0xFF7A8177u
#define K_SEG     0xFF1C211Eu /* lit segment */
#define K_GHOST   0xFFBAC1B6u /* unlit segment, faintly visible */

/* ------------------------------------------------------------------ settings */
static volatile int volume = 100; /* % (volume keys) */
static struct {
    int station; /* 40 / 60 */
    double boost;
    int h24;
    int sending;
} cfg = { 60, 3.0, 0, 1 };

static void cfg_load(void)
{
    FILE *f = fopen("settings.cfg", "r");
    char l[200];
    while (f && fgets(l, sizeof l, f)) {
        char *v = strchr(l, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(l, "station")) cfg.station = atoi(v) == 40 ? 40 : 60;
        else if (!strcmp(l, "boost")) cfg.boost = atof(v);
        else if (!strcmp(l, "clock24")) cfg.h24 = atoi(v) != 0;
        else if (!strcmp(l, "volume")) volume = atoi(v);
    }
    if (f) fclose(f);
    if (volume < 0 || volume > 100) volume = 100;
    if (cfg.boost < 1 || cfg.boost > 10) cfg.boost = 3.0;
}

static void cfg_save(void)
{
    FILE *f = fopen("settings.cfg", "w");
    if (!f) return;
    fprintf(f, "# CasioSync settings\nstation=%d\nboost=%.1f\nclock24=%d\nvolume=%d\n", cfg.station, cfg.boost, cfg.h24,
            volume);
    fclose(f);
}

/* ------------------------------------------------------------------ audio */
static SDL_AudioDeviceID adev;
static int arate = 48000;
static long long asample;   /* samples produced since t0 */
static double at0;          /* local time of sample 0 (as heard) */
static double alatency;     /* seconds from producing a sample to hearing it */
static volatile int a_on;

static void audio_cb(void *u, Uint8 *stream, int len)
{
    (void)u;
    int16_t *out = (int16_t *)stream;
    int n = len / 2;
    double heard_now = timesrc_local_now() + alatency;
    double expect = at0 + (double)asample / arate;
    if (asample == 0 || fabs(expect - heard_now) > 0.03) { /* (re)anchor to the clock */
        at0 = heard_now;
        asample = 0;
        expect = heard_now;
    }
    if (!a_on) memset(out, 0, (size_t)len);
    else {
        jjy_cfg c = { cfg.station, cfg.boost, 0 };
        jjy_fill(out, n, arate, expect, &c);
        if (volume < 100)
            for (int i = 0; i < n; i++) out[i] = (int16_t)(out[i] * volume / 100);
    }
    asample += n;
}

static int audio_open(void)
{
    SDL_AudioSpec w, have;
    SDL_zero(w);
    w.freq = 48000; /* the carrier trick needs a real 48 kHz output, no resampling */
    w.format = AUDIO_S16SYS;
    w.channels = 1;
    w.samples = 1024;
    w.callback = audio_cb;
    adev = SDL_OpenAudioDevice(NULL, 0, &w, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!adev) { fprintf(stderr, "audio: %s\n", SDL_GetError()); return 0; }
    arate = have.freq;
    alatency = 2.0 * have.samples / arate + 0.010;
    fprintf(stderr, "audio: %d Hz, %d samples, latency ~%.0f ms\n", arate, have.samples, alatency * 1000);
    SDL_PauseAudioDevice(adev, 0);
    return 1;
}

/* ------------------------------------------------------------------ drawing helpers */

/* darkens what's already there (ghost segments on any LCD colour, e.g. the orange light) */
static void darken(int x, int y, int w, int h, int pct)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int j = 0; j < h; j++) {
        uint32_t *p = fb + (y + j) * W + x;
        for (int i = 0; i < w; i++) {
            uint32_t v = p[i];
            uint32_t r = ((v >> 16) & 255) * (100 - pct) / 100, g = ((v >> 8) & 255) * (100 - pct) / 100,
                     b = (v & 255) * (100 - pct) / 100;
            p[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

/* ghost colour marker: segments drawn with this "colour" darken the background instead */
#define GHOST 0x00000001u

/* convex polygon fill */
static void fill_poly(const float *px, const float *py, int n, uint32_t c)
{
    float ymin = py[0], ymax = py[0];
    for (int i = 1; i < n; i++) { if (py[i] < ymin) ymin = py[i]; if (py[i] > ymax) ymax = py[i]; }
    for (int y = (int)ceilf(ymin); y <= (int)floorf(ymax); y++) {
        float xl = 1e9f, xr = -1e9f, fy = y + 0.5f;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            float y0 = py[i], y1 = py[j];
            if ((fy < y0) == (fy < y1)) continue;
            float x = px[i] + (fy - y0) * (px[j] - px[i]) / (y1 - y0);
            if (x < xl) xl = x;
            if (x > xr) xr = x;
        }
        if (xr < xl) continue;
        int x0 = (int)lroundf(xl), w = (int)lroundf(xr) - x0;
        if (c == GHOST) darken(x0, y, w, 1, 6);
        else fill(x0, y, w, 1, c);
    }
}

static void round_rect(int x, int y, int w, int h, int r, uint32_t c)
{
    for (int j = 0; j < h; j++) {
        int in = 0;
        if (j < r) in = r - (int)sqrtf((float)(r * r - (r - j) * (r - j)));
        else if (j >= h - r) in = r - (int)sqrtf((float)(r * r - (j - (h - r - 1)) * (j - (h - r - 1))));
        fill(x + in, y + j, w - 2 * in, 1, c);
    }
}

/* seven-segment digit, slanted like an LCD watch face.
 * segments: a top, b top-right, c bottom-right, d bottom, e bottom-left, f top-left, g middle */
static const unsigned char SEG7[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };

static void seg_poly(float x0, float y0, float w, float h, float slant, const float *ux, const float *uy, int n,
                     uint32_t c)
{
    float px[8], py[8];
    for (int i = 0; i < n; i++) {
        py[i] = y0 + uy[i];
        px[i] = x0 + ux[i] + slant * (1.0f - uy[i] / h);
    }
    (void)w;
    fill_poly(px, py, n, c);
}

static void digit7(int x, int y, int w, int h, int t, int d, uint32_t on, uint32_t ghost)
{
    float slant = h * 0.12f, g = t * 0.18f + 1; /* g = gap between segments */
    float hx0 = t * 0.5f, hx1 = w - t * 0.5f, ym = h / 2.0f;
    unsigned mask = d < 0 ? 0 : SEG7[d % 10];
    for (int s = 0; s < 7; s++) {
        uint32_t c = (mask >> s) & 1 ? on : ghost;
        if (!c) continue;
        float ux[6], uy[6];
        if (s == 0 || s == 3 || s == 6) { /* horizontal */
            float yc = s == 0 ? t * 0.5f : s == 3 ? h - t * 0.5f : ym;
            float a = hx0 + g, b = hx1 - g;
            float ux_[6] = { a, a + t * 0.5f, b - t * 0.5f, b, b - t * 0.5f, a + t * 0.5f };
            float uy_[6] = { yc, yc - t * 0.5f, yc - t * 0.5f, yc, yc + t * 0.5f, yc + t * 0.5f };
            memcpy(ux, ux_, sizeof ux);
            memcpy(uy, uy_, sizeof uy);
        } else { /* vertical */
            float xc = (s == 1 || s == 2) ? hx1 : hx0;
            float a = (s == 1 || s == 5) ? t * 0.5f + g : ym + g, b = (s == 1 || s == 5) ? ym - g : h - t * 0.5f - g;
            float ux_[6] = { xc, xc + t * 0.5f, xc + t * 0.5f, xc, xc - t * 0.5f, xc - t * 0.5f };
            float uy_[6] = { a, a + t * 0.5f, b - t * 0.5f, b, b - t * 0.5f, a + t * 0.5f };
            memcpy(ux, ux_, sizeof ux);
            memcpy(uy, uy_, sizeof uy);
        }
        seg_poly((float)x, (float)y, (float)w, (float)h, slant, ux, uy, 6, c);
    }
}

/* two digits with ghost segments; leading zero hidden for hours (like the real clock) */
static int digits2(int x, int y, int w, int h, int t, int gap, int v, int hide_lead)
{
    int tens = v / 10, ones = v % 10;
    digit7(x, y, w, h, t, hide_lead && tens == 0 ? -1 : tens, K_SEG, GHOST);
    digit7(x + w + gap, y, w, h, t, ones, K_SEG, GHOST);
    return x + 2 * w + gap;
}

/* thick line as a quad */
static void line(float x0, float y0, float x1, float y1, float th, uint32_t c)
{
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if (l < 0.01f) return;
    float nx = -dy / l * th / 2, ny = dx / l * th / 2;
    float px[4] = { x0 + nx, x1 + nx, x1 - nx, x0 - nx }, py[4] = { y0 + ny, y1 + ny, y1 - ny, y0 - ny };
    fill_poly(px, py, 4, c);
}

/* satellite dish on a stand (reception mark, like the clock's), waves while sending.
 * Drawn in a ~56 x 44 box at (x, y). */
static void dish(int x, int y, int sending, uint32_t c)
{
    /* stand: three stacked bars, shorter towards the top */
    fill(x + 8, y + 40, 40, 3, c);
    fill(x + 13, y + 35, 30, 3, c);
    fill(x + 18, y + 30, 20, 3, c);
    /* dish: a tilted bowl (lower half of a rotated ellipse), opening to the upper right */
    float cx = x + 24, cy = y + 22, ra = 19, rb = 8, rot = -0.55f;
    float px[20], py[20];
    int n = 0;
    for (int i = 0; i <= 18; i++) {
        float a = (float)M_PI * i / 18; /* 0..pi: lower half */
        float ex = ra * cosf(a), ey = rb * sinf(a);
        px[n] = cx + ex * cosf(rot) - ey * sinf(rot);
        py[n] = cy + ex * sinf(rot) + ey * cosf(rot);
        n++;
    }
    /* the dish body is mirrored horizontally around the stand's centre (user's choice); waves are not */
    float mx = 2.0f * (x + 28);
    for (int i = 0; i < n; i++) px[i] = mx - px[i];
    fill_poly(px, py, n, c);
    line(mx - cx, cy + 4, mx - (cx - 2), (float)y + 30, 3, c); /* post down to the stand */
    /* feed (receiver) in front of the bowl on its axis, held by two struts from the bowl */
    float bcx = mx - cx, ax = cosf(rot), ay = -sinf(rot); /* mirrored bowl centre and major-axis direction */
    float nx = ay, ny = -ax;                               /* bowl axis, pointing out of the bowl (up-right) */
    if (ny > 0) { nx = -nx; ny = -ny; }
    float fx = bcx + nx * 16, fy = cy + ny * 16;
    line(bcx - ax * 7, cy - ay * 7, fx, fy, 2, c);
    line(bcx + ax * 7, cy + ay * 7, fx, fy, 2, c);
    fill((int)fx - 3, (int)fy - 3, 6, 6, c);
    /* waves coming in to the dish along its axis, one more each step while sending */
    float axis = atan2f(ny, nx);
    int phase = sending ? (int)(SDL_GetTicks() / 300) % 4 : 0;
    for (int k = 0; k < 3; k++) {
        if (sending && k >= phase) break; /* innermost first: waves go out from the dish (sending) */
        uint32_t wc = sending ? c : GHOST;
        float r = 10 + k * 7;
        for (int i = 0; i < 10; i++) {
            float a0 = axis - 0.6f + i * 0.12f, a1 = a0 + 0.12f;
            line(fx + r * cosf(a0), fy + r * sinf(a0), fx + r * cosf(a1), fy + r * sinf(a1), 2.2f, wc);
        }
    }
}

/* ------------------------------------------------------------------ screen */

static int screen_off;
static unsigned long disp_saved;
static void backlight(int on)
{
#ifdef RG35XX
    int fd = open("/dev/disp", O_RDWR);
    if (fd >= 0) {
        unsigned long a[4] = { 0, 0, 0, 0 };
        if (!on) { int cur = ioctl(fd, 0x103, a); if (cur > 0 && cur <= 255) disp_saved = (unsigned long)cur; }
        a[1] = on ? (disp_saved ? disp_saved : 128) : 0;
        ioctl(fd, 0x102, a);
        close(fd);
    }
    fd = open("/dev/fb0", O_RDWR);
    if (fd >= 0) { ioctl(fd, FBIOBLANK, on ? FB_BLANK_UNBLANK : FB_BLANK_POWERDOWN); close(fd); }
#else
    (void)on;
    (void)disp_saved;
#endif
}
static void screen_restore(void) { if (screen_off) { screen_off = 0; backlight(1); } }
static void fatal_sig(int s) { screen_restore(); signal(s, SIG_DFL); raise(s); }

static char toast[160];
static Uint32 toast_t;
static void show_toast(const char *s) { snprintf(toast, sizeof toast, "%s", s); toast_t = SDL_GetTicks(); }

/* Select + A: the clock's orange illuminator. On for 5 s, fading out over the last 0.6 s. */
static Uint32 light_until;
static Uint32 vol_shown;

static float light_level(void)
{
    if (!light_until) return 0;
    Sint32 left = (Sint32)(light_until - SDL_GetTicks());
    if (left <= 0) { light_until = 0; return 0; }
    return left > 600 ? 1.0f : left / 600.0f;
}

static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    uint32_t o = 0xFF000000u;
    for (int s = 0; s <= 16; s += 8) {
        int ca = (a >> s) & 255, cb = (b >> s) & 255;
        o |= (uint32_t)(ca + (cb - ca) * t) << s;
    }
    return o;
}

/* LCD glass: plain grey-green, or lit orange (bright centre, darker edges, like an
 * LED-lit LCD) blended by level */
static void lcd_glass(int x, int y, int w, int h, int r, float level)
{
    float cx = x + w / 2.0f, cy = y + h / 2.0f;
    for (int j = 0; j < h; j++) {
        int in = 0;
        if (j < r) in = r - (int)sqrtf((float)(r * r - (r - j) * (r - j)));
        else if (j >= h - r) in = r - (int)sqrtf((float)(r * r - (j - (h - r - 1)) * (j - (h - r - 1))));
        uint32_t *p = fb + (y + j) * W;
        for (int i = in; i < w - in; i++) {
            uint32_t c = K_LCD;
            if (level > 0) {
                float dx = (x + i - cx) / (w / 2.0f), dy = (y + j - cy) / (h / 2.0f);
                float d = sqrtf(dx * dx * 0.8f + dy * dy);
                if (d > 1) d = 1;
                uint32_t org = mix(0xFFFFA63Cu, 0xFFE0701Cu, d * d); /* centre -> edge */
                c = mix(K_LCD, org, level);
            }
            p[x + i] = c;
        }
    }
}

/* glass over the LCD: a soft sheen along the top plus a diagonal reflection band, drawn over everything */
static float smooth01(float e0, float e1, float v)
{
    float t = (v - e0) / (e1 - e0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

static void glass_reflect(int x, int y, int w, int h, int r)
{
    for (int j = 0; j < h; j++) {
        int in = 0;
        if (j < r) in = r - (int)sqrtf((float)(r * r - (r - j) * (r - j)));
        else if (j >= h - r) in = r - (int)sqrtf((float)(r * r - (j - (h - r - 1)) * (j - (h - r - 1))));
        float fy = (float)j / h;
        float top = fy < 0.42f ? 0.16f * (1 - fy / 0.42f) * (1 - fy / 0.42f) : 0; /* sheen from the top */
        if (j == 1 || j == 2) top += 0.22f;                                        /* bright top edge */
        uint32_t *p = fb + (y + j) * W + x;
        for (int i = in; i < w - in; i++) {
            float u = ((float)i + (h - j) * 0.55f) / (w + h * 0.55f); /* diagonal position, rises to the right */
            float band = 0.11f * smooth01(0.50f, 0.56f, u) * (1 - smooth01(0.66f, 0.74f, u))
                       + 0.06f * smooth01(0.77f, 0.79f, u) * (1 - smooth01(0.81f, 0.84f, u)); /* + a thin one */
            float a = top + band;
            if (a <= 0) continue;
            uint32_t v = p[i];
            int rr = (v >> 16) & 255, gg = (v >> 8) & 255, bb = v & 255;
            rr += (int)((255 - rr) * a);
            gg += (int)((255 - gg) * a);
            bb += (int)((255 - bb) * a);
            p[i] = 0xFF000000u | (uint32_t)rr << 16 | (uint32_t)gg << 8 | (uint32_t)bb;
        }
    }
}

static void draw(void)
{
    timesrc_state ts;
    timesrc_get(&ts);
    double now = timesrc_local_now();
    time_t t = (time_t)floor(now);
    struct tm tm;
    gmtime_r(&t, &tm);

    /* case + faceplate */
    fill(0, 0, W, H, K_BODY);
    fill(0, H - 40, W, 40, K_BODY2);
    round_rect(14, 10, W - 28, H - 20, 26, 0xFF8E908Cu);
    round_rect(16, 12, W - 32, H - 24, 24, K_FACE);
    round_rect(26, 22, W - 52, H - 44, 18, K_BLUE);
    round_rect(30, 26, W - 60, H - 52, 15, K_FACE);

    /* top labels (own name, classic style) */
    text(56, 34, 26, K_WHITE, "ATOMIC CLOCK SYNC");
    char st[48];
    snprintf(st, sizeof st, "jjy transmitter");
    text(W - 56 - text_w(22, st), 38, 22, K_AMBER, st);
    fill(46, 70, W - 92, 1, 0xFF6A6E70u);
    fill(52, 82, 14, 4, K_RED);
    char loc[120];
    if (ts.geo_ok) snprintf(loc, sizeof loc, "%s   UTC%+.1f", ts.place, ts.offset_s / 3600.0);
    else snprintf(loc, sizeof loc, "DEVICE TIME ZONE");
    for (char *p = loc; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    char lf[120];
    text_fit(lf, sizeof lf, loc, 15, 380);
    text(72, 76, 15, K_WHITE, lf);
    snprintf(st, sizeof st, "JJY %d kHz", cfg.station);
    text(W - 56 - text_w(17, st), 75, 17, K_WHITE, st);

    /* LCD window */
    int lx = 56, ly = 104, lw = W - 112, lh = 262;
    round_rect(lx - 4, ly - 4, lw + 8, lh + 8, 14, 0xFF4A4E4Cu);
    float lit = light_level();
    round_rect(lx - 2, ly - 2, lw + 4, lh + 4, 13, mix(0xFFA2A49Eu, 0xFFFFC27Au, lit));
    lcd_glass(lx, ly, lw, lh, 12, lit);
    uint32_t lcd_now = mix(K_LCD, 0xFFFFA63Cu, lit); /* for cut-outs (OK text, dish gaps) */

    /* top row: weekday, month / day (moved left to leave the corner for the dish) */
    static const char *wd[] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
    text(lx + 22, ly + 16, 24, K_SEG, wd[tm.tm_wday]);
    int dx = lx + lw - 330;
    int ex = digits2(dx, ly + 12, 30, 54, 8, 6, tm.tm_mon + 1, 1);
    text(ex + 4, ly + 46, 14, K_SEG, "M");
    ex = digits2(ex + 28, ly + 12, 30, 54, 8, 6, tm.tm_mday, 1);
    text(ex + 4, ly + 46, 14, K_SEG, "D");

    /* reception mark: satellite dish in the upper right corner, clear of the date */
    int sending = cfg.sending && a_on;
    dish(lx + lw - 104, ly + 30, sending, K_SEG); /* waves reach ~24 px up/right of the dish: keep inside */

    /* AM / PM like the clock's small marker */
    int hr = tm.tm_hour;
    if (!cfg.h24) {
        text(lx + 24, ly + 112, 24, K_SEG, hr < 12 ? "AM" : "PM");
        hr = hr % 12 ? hr % 12 : 12;
    } else {
        text(lx + 24, ly + 112, 18, mix(lcd_now, K_SEG, 0.3f), "24H");
    }

    /* big HH:MM */
    int bx = lx + 84, by = ly + 74, bw = 62, bh = 134, bt = 15;
    int x2 = digits2(bx, by, bw, bh, bt, 12, hr, !cfg.h24);
    /* colon: two slanted dots */
    fill(x2 + 17, by + 36, 11, 12, K_SEG);
    fill(x2 + 11, by + 88, 11, 12, K_SEG);
    int x3 = digits2(x2 + 38, by, bw, bh, bt, 12, tm.tm_min, 0);

    /* right column: seconds, bottom-aligned with the hours and minutes */
    int rx0 = x3 + 26;
    digits2(rx0, by + 70, 34, 64, 8, 7, tm.tm_sec, 0);

    /* volume, briefly, after a volume key */
    if (vol_shown && SDL_GetTicks() - vol_shown < 1500) {
        char v[16];
        snprintf(v, sizeof v, "VOL %d", volume);
        text(lx + 24, ly + 160, 18, K_SEG, v);
    }

    /* 60-second time code strip (current second dark, passed ones mid, the rest ghost) */
    float frame[60];
    jjy_frame(floor(now / 60.0) * 60.0, 0, frame);
    int sx = lx + 22, sy = ly + lh - 30, sw = (lw - 44) / 60;
    for (int i = 0; i < 60; i++) {
        int hgt = frame[i] < 0.3f ? 18 : frame[i] < 0.6f ? 12 : 6;
        if (i == tm.tm_sec) fill(sx + i * sw, sy + 18 - hgt, sw - 2, hgt, K_SEG);
        else darken(sx + i * sw, sy + 18 - hgt, sw - 2, hgt, i < tm.tm_sec ? 30 : 6);
    }

    glass_reflect(lx, ly, lw, lh, 12);

    /* bottom bands */
    int yb = H - 104;
    fill(46, yb - 8, W - 92, 1, 0xFF6A6E70u);
    float bpx[4] = { 46, 360, 344, 46 }, bpy[4] = { (float)yb, (float)yb, (float)yb + 32, (float)yb + 32 };
    fill_poly(bpx, bpy, 4, K_BLUE);
    char boost[40];
    snprintf(boost, sizeof boost, "SIGNAL BOOST x%.1f", cfg.boost);
    text(58, yb + 5, 20, K_AMBER, boost);
    /* status box (red outline like the ALARM label) */
    int rx = 372, rw = W - 46 - rx;
    float o1[4] = { (float)rx + 10, (float)rx + rw, (float)rx + rw - 10, (float)rx };
    float o2[4] = { (float)yb, (float)yb, (float)yb + 32, (float)yb + 32 };
    fill_poly(o1, o2, 4, K_RED);
    float i1[4] = { (float)rx + 12, (float)rx + rw - 3, (float)rx + rw - 12, (float)rx + 3 };
    float i2[4] = { (float)yb + 2, (float)yb + 2, (float)yb + 30, (float)yb + 30 };
    fill_poly(i1, i2, 4, K_FACE);
    const char *stt = sending ? "SENDING" : "STOPPED";
    text(rx + rw / 2 - text_w(22, stt) / 2, yb + 4, 22, sending ? K_RED : 0xFF8A8E90u, stt);

    /* help line */
    const char *hint = "A send  L/R 40/60k  U/D boost  Y 12/24h  SELECT light  SEL+B screen off  SEL+START exit";
    char hf[200];
    text_fit(hf, sizeof hf, hint, 13, W - 92);
    text(46, yb + 42, 13, 0xFF9A9EA0u, hf);
    if (!ts.ntp_ok)
        text(46, yb + 58, 13, K_AMBER, ts.checking ? "Getting the time from the internet..." : "No internet time - using the device clock");

    if (toast[0] && SDL_GetTicks() - toast_t < 2500) {
        int tw = text_w(18, toast);
        fill(W / 2 - tw / 2 - 14, 200, tw + 28, 34, 0xFF22384Bu);
        text(W / 2 - tw / 2, 206, 18, K_WHITE, toast);
    }
}

/* ------------------------------------------------------------------ input */

enum { A_LEFT, A_RIGHT, A_UP, A_DOWN, A_A, A_B, A_X, A_Y, A_L1, A_R1, A_L2, A_R2, A_SELECT, A_START, A_MENU,
       A_VOLUP, A_VOLDN, A_COUNT };
static const int btn_map[A_COUNT] = {
    [A_LEFT] = -1, [A_RIGHT] = -1, [A_UP] = -1, [A_DOWN] = -1,
    [A_A] = 0, [A_B] = 1, [A_X] = 3, [A_Y] = 2, [A_L1] = 4, [A_R1] = 5, [A_L2] = 9, [A_R2] = 10,
    [A_SELECT] = 6, [A_START] = 7, [A_MENU] = 8, [A_VOLUP] = 14, [A_VOLDN] = 13,
};
static int pressed[A_COUNT], quit, wake_hold;

static void action(int a)
{
    if (screen_off) { screen_off = 0; backlight(1); wake_hold = 1; return; }
    if (wake_hold) return;
    if ((a == A_START && pressed[A_SELECT]) || (a == A_SELECT && pressed[A_START]) || a == A_MENU) { quit = 1; return; }
    if ((a == A_B && pressed[A_SELECT]) || (a == A_SELECT && pressed[A_B])) {
        screen_off = 1;
        backlight(0);
        return;
    }
    if (a == A_VOLUP || a == A_VOLDN) {
        volume = a == A_VOLUP ? (volume <= 95 ? volume + 5 : 100) : (volume >= 5 ? volume - 5 : 0);
        vol_shown = SDL_GetTicks();
        cfg_save();
        return;
    }
    if (a == A_SELECT) return;
    switch (a) {
    case A_A:
    case A_START:
        cfg.sending = !cfg.sending;
        a_on = cfg.sending;
        show_toast(cfg.sending ? "Sending - put the clock next to the speaker" : "Stopped");
        break;
    case A_LEFT: cfg.station = 40; cfg_save(); show_toast("JJY 40 kHz (East Japan)"); break;
    case A_RIGHT: cfg.station = 60; cfg_save(); show_toast("JJY 60 kHz (West Japan)"); break;
    case A_UP: if (cfg.boost < 10) cfg.boost += 0.5; cfg_save(); break;
    case A_DOWN: if (cfg.boost > 1) cfg.boost -= 0.5; cfg_save(); break;
    case A_Y: cfg.h24 = !cfg.h24; cfg_save(); break;
    }
}

/* Select alone (pressed and released with nothing else) toggles the orange light;
 * Select + B / Select + Start stay combos */
static int select_solo;

static void set_pressed(int a, int down)
{
    if (down && !pressed[a]) {
        if (a == A_SELECT) select_solo = !screen_off && !wake_hold;
        else select_solo = 0;
        pressed[a] = 1;
        action(a);
    } else if (!down && pressed[a]) {
        pressed[a] = 0;
        if (a == A_SELECT && select_solo && !quit && !screen_off) light_until = light_until ? 0 : SDL_GetTicks() + 5000;
        select_solo = a == A_SELECT ? 0 : select_solo;
        int any = 0;
        for (int i = 0; i < A_COUNT; i++) any |= pressed[i];
        if (!any) wake_hold = 0;
    }
}

static void handle(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_QUIT: quit = 1; break;
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        if (e->key.repeat) break;
        int a = -1;
        switch (e->key.keysym.sym) {
        case SDLK_LEFT: a = A_LEFT; break;
        case SDLK_RIGHT: a = A_RIGHT; break;
        case SDLK_UP: a = A_UP; break;
        case SDLK_DOWN: a = A_DOWN; break;
        case SDLK_z: a = A_A; break;
        case SDLK_x: a = A_B; break;
        case SDLK_a: a = A_Y; break;
        case SDLK_BACKSPACE: a = A_SELECT; break;
        case SDLK_RETURN: a = A_START; break;
        case SDLK_ESCAPE: a = A_MENU; break;
        case SDLK_MINUS: a = A_VOLDN; break;
        case SDLK_EQUALS: a = A_VOLUP; break;
        }
        if (a >= 0) set_pressed(a, e->type == SDL_KEYDOWN);
        break;
    }
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP:
        for (int a = A_A; a < A_COUNT; a++)
            if (btn_map[a] == e->jbutton.button) set_pressed(a, e->type == SDL_JOYBUTTONDOWN);
        break;
    case SDL_JOYHATMOTION: {
        int v = e->jhat.value;
        set_pressed(A_UP, (v & SDL_HAT_UP) != 0);
        set_pressed(A_DOWN, (v & SDL_HAT_DOWN) != 0);
        set_pressed(A_LEFT, (v & SDL_HAT_LEFT) != 0);
        set_pressed(A_RIGHT, (v & SDL_HAT_RIGHT) != 0);
        break;
    }
    }
}

/* ------------------------------------------------------------------ main */

/* --wav out.wav seconds: writes the signal (48 kHz mono) from the next minute on, for testing */
static int write_wav(const char *path, int secs, int station)
{
    int rate = 48000, n = rate * secs;
    int16_t *b = malloc(sizeof *b * (size_t)n);
    double t0 = ceil(timesrc_local_now() / 60.0) * 60.0;
    jjy_cfg c = { station, 3.0, 0 };
    jjy_fill(b, n, rate, t0, &c);
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    unsigned dl = (unsigned)n * 2, v;
    fwrite("RIFF", 1, 4, f); v = 36 + dl; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    v = 16; fwrite(&v, 4, 1, f);
    unsigned short s = 1; fwrite(&s, 2, 1, f); s = 1; fwrite(&s, 2, 1, f);
    v = (unsigned)rate; fwrite(&v, 4, 1, f); v = (unsigned)rate * 2; fwrite(&v, 4, 1, f);
    s = 2; fwrite(&s, 2, 1, f); s = 16; fwrite(&s, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&dl, 4, 1, f); fwrite(b, 2, (size_t)n, f);
    fclose(f);
    time_t tt = (time_t)t0;
    struct tm tm;
    gmtime_r(&tt, &tm);
    printf("wav starts at local %04d-%02d-%02d %02d:%02d:00 (wday %d, yday %d)\n", tm.tm_year + 1900, tm.tm_mon + 1,
           tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_wday, tm.tm_yday + 1);
    free(b);
    return 0;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    char exe[512];
    ssize_t el = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (el > 0) { exe[el] = 0; char *sl = strrchr(exe, '/'); if (sl) { *sl = 0; if (chdir(exe) != 0) perror("chdir"); } }
    cfg_load();
    timesrc_start();
    if (argc >= 4 && !strcmp(argv[1], "--wav")) {
        sleep(4); /* let the time source answer */
        return write_wav(argv[2], atoi(argv[3]), argc >= 5 ? atoi(argv[4]) : cfg.station);
    }
    const char *shot = argc >= 4 && !strcmp(argv[1], "--shot") ? argv[2] : NULL;
    int shot_secs = shot ? atoi(argv[3]) : 0;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
#ifdef RG35XX
    Uint32 wf = SDL_WINDOW_FULLSCREEN;
#else
    Uint32 wf = 0;
#endif
    SDL_Window *win = SDL_CreateWindow("CasioSync", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, wf);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    SDL_RenderSetLogicalSize(ren, W, H);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
    SDL_ShowCursor(SDL_DISABLE);
    for (int i = 0; i < SDL_NumJoysticks(); i++) SDL_JoystickOpen(i);
    char cwd[512];
    font_init(getcwd(cwd, sizeof cwd) ? cwd : ".");
    atexit(screen_restore);
    signal(SIGSEGV, fatal_sig);
    signal(SIGTERM, fatal_sig);
    a_on = cfg.sending;
    if (!audio_open()) show_toast("No sound output!");

    while (!quit) {
        Uint32 t0 = SDL_GetTicks();
        SDL_Event e;
        while (SDL_PollEvent(&e)) handle(&e);
        if (screen_off && !shot) { SDL_Delay(50); continue; }
        if (shot && getenv("CASIO_LIGHT")) light_until = SDL_GetTicks() + 5000; /* screenshot of the lit LCD */
        draw();
        SDL_UpdateTexture(tex, NULL, fb, W * 4);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        Uint32 dt = SDL_GetTicks() - t0;
        if (dt < 33) SDL_Delay(33 - dt);
        if (shot && SDL_GetTicks() > (Uint32)shot_secs * 1000) {
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(fb, W, H, 32, W * 4, SDL_PIXELFORMAT_ARGB8888);
            SDL_SaveBMP(s, shot);
            SDL_FreeSurface(s);
            break;
        }
    }
    if (adev) SDL_CloseAudioDevice(adev);
    screen_restore();
    cfg_save();
    SDL_Quit();
    return 0;
}
