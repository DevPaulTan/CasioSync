/* JJY time code + audio (see jjy.h). */
#include "jjy.h"

#include <math.h>
#include <string.h>
#include <time.h>

double jjy_carrier_hz(int station_khz) { return station_khz == 60 ? 12000.0 : 40000.0 / 3.0; }

/* bit: value >= weight -> 1 (0.5 s), else 0 (0.8 s); counts parity */
static int put_bit(float *f, int s, int *value, int weight, int *pa)
{
    int b = *value >= weight;
    if (b) *value -= weight;
    if (pa) *pa += b;
    f[s] = b ? 0.5f : 0.8f;
    return b;
}

void jjy_frame(double t_minute, int summer, float f[60])
{
    time_t t = (time_t)floor(t_minute);
    struct tm tm;
    gmtime_r(&t, &tm); /* t is already local time */
    int minute = tm.tm_min, hour = tm.tm_hour, year = (tm.tm_year + 1900) % 100;
    int wday = tm.tm_wday, yday = tm.tm_yday + 1;
    for (int i = 0; i < 60; i++) f[i] = 0.8f;
    static const int markers[] = { 0, 9, 19, 29, 39, 49, 59 };
    for (int i = 0; i < 7; i++) f[markers[i]] = 0.2f;

    int pa = 0, pa_min, pa_hour;
    static const int wmin[] = { 40, 20, 10, 16, 8, 4, 2, 1 }; /* 16 = always-0 filler */
    for (int i = 0; i < 8; i++) put_bit(f, 1 + i, &minute, wmin[i], &pa);
    pa_min = pa;
    pa = 0;
    static const int whour[] = { 80, 40, 20, 10, 16, 8, 4, 2, 1 };
    for (int i = 0; i < 9; i++) put_bit(f, 10 + i, &hour, whour[i], &pa);
    pa_hour = pa;
    static const int wday1[] = { 800, 400, 200, 100, 160, 80, 40, 20, 10 };
    for (int i = 0; i < 9; i++) put_bit(f, 20 + i, &yday, wday1[i], NULL);
    static const int wday2[] = { 8, 4, 2, 1 };
    for (int i = 0; i < 4; i++) put_bit(f, 30 + i, &yday, wday2[i], NULL);
    int z = 0, p;
    put_bit(f, 34, &z, 1, NULL);
    z = 0;
    put_bit(f, 35, &z, 1, NULL);
    p = pa_hour % 2;
    put_bit(f, 36, &p, 1, NULL); /* PA1: hour parity */
    p = pa_min % 2;
    put_bit(f, 37, &p, 1, NULL); /* PA2: minute parity */
    z = 0;
    put_bit(f, 38, &z, 1, NULL); /* SU1 */
    p = summer ? 1 : 0;
    put_bit(f, 40, &p, 1, NULL); /* SU2 */
    static const int wyear[] = { 80, 40, 20, 10, 8, 4, 2, 1 };
    for (int i = 0; i < 8; i++) put_bit(f, 41 + i, &year, wyear[i], NULL);
    static const int wwd[] = { 4, 2, 1 };
    for (int i = 0; i < 3; i++) put_bit(f, 50 + i, &wday, wwd[i], NULL);
    for (int s = 53; s <= 58; s++) { /* leap second 0, rest 0 */
        z = 0;
        put_bit(f, s, &z, 1, NULL);
    }
}

void jjy_fill(int16_t *buf, int n, int rate, double t0, const jjy_cfg *c)
{
    static double cached_minute = -1;
    static int cached_summer = -1;
    static float frame[60];
    static double phase; /* carrier phase in cycles, runs continuously */
    double fc = jjy_carrier_hz(c->station_khz), dph = fc / rate;
    double boost = c->boost < 1 ? 1 : c->boost;
    for (int i = 0; i < n; i++) {
        double t = t0 + (double)i / rate;
        double minute = floor(t / 60.0) * 60.0;
        if (minute != cached_minute || c->summer != cached_summer) {
            jjy_frame(minute, c->summer, frame);
            cached_minute = minute;
            cached_summer = c->summer;
        }
        int sec = (int)(t - minute);
        if (sec < 0) sec = 0;
        if (sec > 59) sec = 59;
        double frac = t - floor(t);
        double v = 0;
        if (frac < frame[sec]) {
            v = sin(2 * M_PI * phase) * boost;
            if (v > 1) v = 1;
            if (v < -1) v = -1;
        }
        phase += dph;
        if (phase >= 1) phase -= floor(phase);
        buf[i] = (int16_t)(v * 32000);
    }
}
