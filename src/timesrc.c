/* NTP + IP location time source (see timesrc.h). */
#define _GNU_SOURCE
#include "timesrc.h"

#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static timesrc_state S;
static double delta_s; /* NTP UTC - device clock */

static double wall(void)
{
    struct timeval t;
    gettimeofday(&t, NULL);
    return t.tv_sec + t.tv_usec / 1e6;
}

double timesrc_local_now(void)
{
    pthread_mutex_lock(&m);
    double d = delta_s;
    long off = S.offset_s;
    int geo = S.geo_ok;
    pthread_mutex_unlock(&m);
    double utc = wall() + d;
    if (!geo) { /* device time zone */
        time_t t = (time_t)utc;
        struct tm lt;
        localtime_r(&t, &lt);
        off = lt.tm_gmtoff;
    }
    return utc + off;
}

/* SNTP: UTC from one server, or 0 */
static double sntp(const char *host)
{
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, "123", &hints, &res) != 0) return 0;
    int s = socket(res->ai_family, SOCK_DGRAM, 0);
    double out = 0;
    if (s >= 0) {
        unsigned char pkt[48] = { 0x23 };
        double t0 = wall();
        if (sendto(s, pkt, sizeof pkt, 0, res->ai_addr, res->ai_addrlen) == (ssize_t)sizeof pkt) {
            struct pollfd pf = { s, POLLIN, 0 };
            if (poll(&pf, 1, 3000) > 0 && recv(s, pkt, sizeof pkt, 0) == (ssize_t)sizeof pkt && (pkt[0] & 7) == 4) {
                double t1 = wall();
                unsigned long sec = ((unsigned long)pkt[40] << 24) | (pkt[41] << 16) | (pkt[42] << 8) | pkt[43];
                unsigned long fr = ((unsigned long)pkt[44] << 24) | (pkt[45] << 16) | (pkt[46] << 8) | pkt[47];
                if (sec > 2208988800UL) out = (double)(sec - 2208988800UL) + fr / 4294967296.0 + (t1 - t0) / 2;
            }
        }
        close(s);
    }
    freeaddrinfo(res);
    return out;
}

/* plain HTTP GET, body into out */
static int http_get(const char *host, const char *path, char *out, size_t n)
{
    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, "80", &hints, &res) != 0) return -1;
    int s = socket(res->ai_family, SOCK_STREAM, 0);
    struct timeval tv = { 6, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    int ok = s >= 0 && connect(s, res->ai_addr, res->ai_addrlen) == 0;
    freeaddrinfo(res);
    if (!ok) { if (s >= 0) close(s); return -1; }
    char req[300];
    int l = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: casio-sync\r\nConnection: close\r\n\r\n", path, host);
    send(s, req, (size_t)l, MSG_NOSIGNAL);
    size_t got = 0;
    ssize_t k;
    while (got + 1 < n && (k = recv(s, out + got, n - 1 - got, 0)) > 0) got += (size_t)k;
    out[got] = 0;
    close(s);
    char *body = strstr(out, "\r\n\r\n");
    if (!body) return -1;
    memmove(out, body + 4, strlen(body + 4) + 1);
    return 0;
}

static int json_str(const char *j, const char *key, char *out, size_t n)
{
    char k[64];
    snprintf(k, sizeof k, "\"%s\":\"", key);
    const char *p = strstr(j, k);
    if (!p) return 0;
    p += strlen(k);
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
    return 1;
}

static void *worker(void *u)
{
    (void)u;
    for (int round = 0;; round++) {
        pthread_mutex_lock(&m);
        S.checking = 1;
        pthread_mutex_unlock(&m);
        /* time zone + city (once it worked, every hour is plenty: daylight saving) */
        if (!S.geo_ok || round % 6 == 0) {
            char body[2048];
            if (http_get("ip-api.com", "/json/?fields=status,city,country,offset,timezone", body, sizeof body) == 0 &&
                strstr(body, "\"success\"")) {
                char city[48] = "", country[48] = "", tz[64] = "";
                json_str(body, "city", city, sizeof city);
                json_str(body, "country", country, sizeof country);
                json_str(body, "timezone", tz, sizeof tz);
                const char *o = strstr(body, "\"offset\":");
                pthread_mutex_lock(&m);
                if (o) { S.offset_s = atol(o + 9); S.geo_ok = 1; }
                snprintf(S.tz, sizeof S.tz, "%s", tz);
                snprintf(S.place, sizeof S.place, "%s, %s", city, country);
                pthread_mutex_unlock(&m);
                fprintf(stderr, "[time] location %s, %s (UTC%+ld s)\n", S.place, tz, S.offset_s);
            }
        }
        static const char *srv[] = { "pool.ntp.org", "time.google.com", "time.cloudflare.com" };
        double utc = 0;
        for (int i = 0; i < 3 && !utc; i++) utc = sntp(srv[i]);
        pthread_mutex_lock(&m);
        if (utc) {
            delta_s = utc - wall();
            S.ntp_ok = 1;
            S.ntp_err_ms = delta_s * 1000;
        }
        S.checking = 0;
        pthread_mutex_unlock(&m);
        if (utc) fprintf(stderr, "[time] NTP ok, device clock off by %.0f ms\n", delta_s * 1000);
        else fprintf(stderr, "[time] NTP: no answer\n");
        sleep(S.ntp_ok ? 600 : 15); /* retry soon while offline */
    }
    return NULL;
}

void timesrc_start(void)
{
    pthread_t t;
    if (pthread_create(&t, NULL, worker, NULL) == 0) pthread_detach(t);
}

void timesrc_get(timesrc_state *out)
{
    pthread_mutex_lock(&m);
    *out = S;
    pthread_mutex_unlock(&m);
}
