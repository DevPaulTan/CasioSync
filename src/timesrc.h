/* Where the time comes from: exact UTC from NTP servers and the local time zone
 * (offset incl. daylight saving, name, city) from the IP location (ip-api.com),
 * like the SDR app's clock. Falls back to the device clock and time zone. */
#ifndef TIMESRC_H
#define TIMESRC_H

typedef struct {
    int ntp_ok;          /* NTP answered */
    double ntp_err_ms;   /* how far the device clock was off (last check) */
    int geo_ok;          /* location lookup answered */
    long offset_s;       /* seconds east of UTC (incl. daylight saving) */
    char tz[64];         /* e.g. "Asia/Manila" */
    char place[80];      /* e.g. "Bacoor, Philippines" */
    int checking;
} timesrc_state;

void timesrc_start(void);              /* background thread, re-checks every 10 min */
void timesrc_get(timesrc_state *out);
/* Local time now, as seconds since 1970 in local time (UTC + offset). */
double timesrc_local_now(void);

#endif
