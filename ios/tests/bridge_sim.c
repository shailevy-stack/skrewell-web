/* AudioHost.swift's part for bridge_test.mjs: skr_host in real time, in 128-frame callbacks, each heard 3 ms + the
 * output latency after it is rendered. Commands on stdin, one a line; answers on stdout: a 4-byte length, then the bytes. */
#include "skr_host.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void answer(const void *p, uint32_t n) { fwrite(&n, 4, 1, stdout); fwrite(p, 1, n, stdout); fflush(stdout); }
int main(void) {
    const double rate = 48000, latency = 0.012;
    skr_host *h = skr_host_create((float)rate);
    static float L[128], R[128]; static char line[4096]; static uint8_t buf[200000];
    const double t0 = skr_host_now() + 0.05;                  /* frame 0 at the output */
    unsigned long done = 0; unsigned at = 0;
    for (;;) {
        while (t0 + done / rate - skr_host_now() < 0.003) {
            skr_host_render(h, (uint64_t)((t0 + done / rate) * 1e9), (double)done, L, R, 128);
            done += 128;
        }
        struct pollfd p = {0, POLLIN, 0};
        if (poll(&p, 1, 1) <= 0) continue;
        char c;
        if (read(0, &c, 1) != 1) return 0;
        if (c != '\n') { if (at < sizeof line - 1) line[at++] = c; while (poll(&p, 1, 0) > 0 && read(0, &c, 1) == 1 && c != '\n') if (at < sizeof line - 1) line[at++] = c; if (c != '\n') continue; }
        line[at] = 0; at = 0;
        if (!strcmp(line, "poll")) answer(buf, skr_host_poll(h, latency, buf, skr_host_poll_size(8)));
        else if (!strcmp(line, "t0")) { double t = (t0 + latency) * 1000; answer(&t, 8); }      /* frame 0 heard, ms */
        else if (!strcmp(line, "commit")) skr_host_commit(h);
        else if (!strncmp(line, "cap ", 4)) skr_host_cap_begin(h, (uint32_t)atoi(line + 4));
        else if (!strcmp(line, "capture")) {
            uint32_t n = 0; float sr = 0; const float *d = skr_host_cap_get(h, &n, &sr);
            uint8_t *o = calloc(1, 16 + (size_t)n * 8); double r = sr;
            if (d) { memcpy(o, &r, 8); memcpy(o + 8, &n, 4); memcpy(o + 16, d, (size_t)n * 8); }
            answer(o, d ? 16 + n * 8 : 0); free(o); skr_host_cap_free(h);
        } else {
            int c2, used; unsigned off; char hex[1000]; double x[7]; int n = 0;
            if (sscanf(line, "%d %u %999s%n", &c2, &off, hex, &used) != 3) continue;
            for (char *q = line + used, *e; n < 7; q = e) { x[n] = strtod(q, &e); if (e == q) break; n++; }
            if (hex[0] == '-') skr_host_send(h, c2, off, x, n);
            else {
                uint8_t b[SKR_HOST_PATCH];
                for (int i = 0; i < SKR_HOST_PATCH; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); b[i] = (uint8_t)v; }
                skr_host_send_patch(h, b, sizeof b);
            }
        }
    }
}
