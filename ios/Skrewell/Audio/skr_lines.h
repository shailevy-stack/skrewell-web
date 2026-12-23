/* The automation lines, played by the app while the page can't: with the screen off, iOS stops the page but keeps
 * the app running for its sound. The page hands its lines over when it is hidden (linesSnapshot() in src/app.html)
 * and takes them back when it is seen again. This is the page's recPlay(), in C, for lines that only play (no take
 * being recorded, no hand on a control): the same positions, the same takeovers, the same smoothing on the seams.
 * Main thread only; the values reach the engine as the page's own commands would (skr_host_send). */
#ifndef SKR_LINES_H
#define SKR_LINES_H
#include <stdbool.h>
#include <stdint.h>
#include "skr_host.h"

typedef struct skr_lines skr_lines;

skr_lines *skr_lines_create(void);
/* The page's snapshot (see linesSnapshot()), its times already in the host clock (ms). false: not a snapshot. */
bool skr_lines_load(skr_lines *L, const double *a, uint32_t n);
void skr_lines_stop(skr_lines *L);
bool skr_lines_active(const skr_lines *L);
/* Play up to t (host clock, ms): every value that changed goes to the engine. Returns how many commands it sent. */
int skr_lines_tick(skr_lines *L, skr_host *h, double t_ms);

/* for the tests: the same, but each value goes to `out` (id, value) instead of the engine */
typedef void (*skr_lines_out)(void *u, int id, float v);
int skr_lines_tick_to(skr_lines *L, double t_ms, skr_lines_out out, void *u);
#endif
