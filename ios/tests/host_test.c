/* Plays a script (host_test.mjs writes it) through skr_host in callbacks of odd sizes.
 * Script lines: "<block> <cmd> <off> <hex patch | -> <numbers...>"; "end <blocks> <rate>" first.
 * Out: L R as interleaved floats, then every scope batch, for host_test.mjs to compare with worklet.js. */
#include "skr_host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    FILE *s = fopen(argv[1], "r"), *a = fopen(argv[2], "wb"), *b = fopen(argv[3], "wb");
    static char line[4096];
    unsigned blocks; float rate;
    if (!s || !a || !b || !fgets(line, sizeof line, s) || sscanf(line, "end %u %f", &blocks, &rate) != 2) return 2;
    skr_host *h = skr_host_create(rate);
    static float L[4096], R[4096];
    static uint8_t buf[1 << 20];
    static const unsigned sizes[] = {64, 128, 117, 118, 471, 1, 256, 4096, 33, 512};
    unsigned at = 0, total = blocks * SKR_HOST_BLOCK, k = 0, more = fgets(line, sizeof line, s) != 0;
    double busy = 0;
    while (at < total) {
        while (more && (unsigned)atoi(line) * SKR_HOST_BLOCK == at) {
            int blk, c, used; unsigned off; char hex[1000]; double x[7]; int n = 0;
            sscanf(line, "%d %d %u %999s%n", &blk, &c, &off, hex, &used);
            for (char *p = line + used, *q; n < 7; p = q) { x[n] = strtod(p, &q); if (q == p) break; n++; }
            if (hex[0] != '-') {
                uint8_t p[SKR_HOST_PATCH];
                for (int i = 0; i < SKR_HOST_PATCH; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); p[i] = (uint8_t)v; }
                skr_host_send_patch(h, p, sizeof p);
            } else skr_host_send(h, c, off, x, n);
            skr_host_commit(h);
            more = fgets(line, sizeof line, s) != 0;
        }
        unsigned n = sizes[k++ % 10], stop = more ? (unsigned)atoi(line) * SKR_HOST_BLOCK : total;
        if (n > stop - at) n = stop - at;
        double t = skr_host_now();
        skr_host_render(h, 0, at, L, R, n);
        busy += skr_host_now() - t;
        for (unsigned i = 0; i < n; i++) { fwrite(L + i, 4, 1, a); fwrite(R + i, 4, 1, a); }
        at += n;
        uint32_t got = skr_host_poll(h, 0, buf, sizeof buf);
        fwrite(buf + sizeof(skr_host_header), 1, got - sizeof(skr_host_header), b);
    }
    skr_host_stats st; skr_host_get_stats(h, &st);
    fprintf(stderr, "%.1f s of sound in %.2f s; gaps %u, dropped batches %u\n", total / rate, busy, st.gaps, st.dropped);
    return st.gaps || st.dropped;
}
