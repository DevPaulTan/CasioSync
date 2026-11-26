/* JJY time code (Japanese radio clock signal) generated as audio.
 * Same encoding and carrier trick as web-jjy (MIT, shogo82148), which this app
 * replaces: an audible carrier whose harmonics land on the station frequency
 *   JJY 40 kHz: 13.333 kHz carrier (3rd harmonic)
 *   JJY 60 kHz: 12.000 kHz carrier (5th harmonic)
 * switched on at every second for 0.2 s (marker), 0.5 s (bit 1) or 0.8 s (bit 0). */
#ifndef JJY_H
#define JJY_H

#include <stdint.h>

typedef struct {
    int station_khz;   /* 40 or 60 */
    double boost;      /* 1.0 .. 10.0: >1 clips the wave (stronger harmonics) */
    int summer;        /* JJY summer-time bit (SU2) */
} jjy_cfg;

/* Pulse length (0.2 / 0.5 / 0.8 s) of each second of the minute that starts
 * at local time t_minute (seconds since 1970, already in local time). */
void jjy_frame(double t_minute, int summer, float out[60]);

/* Fills n mono samples at the given rate. t0 = local time (seconds since 1970)
 * at which the first sample is heard. */
void jjy_fill(int16_t *buf, int n, int rate, double t0, const jjy_cfg *c);

double jjy_carrier_hz(int station_khz);

#endif
