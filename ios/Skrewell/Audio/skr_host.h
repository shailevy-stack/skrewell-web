/* The app's side of the engine: worklet.js, in C.
 * One thread (main) sends commands and collects scope batches; one thread (audio) renders. They share two lock-free
 * rings, so the audio thread never waits, allocates or takes a lock.
 * The engine always runs in blocks of 128 frames, as in the web app, whatever size iOS asks for: the same patch gives
 * the same samples (ios/tests/host_test.sh compares the two bit for bit). */
#ifndef SKR_HOST_H
#define SKR_HOST_H
#include <stdbool.h>
#include <stdint.h>

#define SKR_HOST_BLOCK 128
#define SKR_HOST_PATCH 440                    /* sizeof(skr_patch): the page knows it by this size too */
#define SKR_HOST_BATCH_PTS (4 * 64 * 16)      /* floats per scope batch: every 2nd of 512 frames, 8 x,y pairs */

typedef struct skr_host skr_host;

/* the page's messages (worklet.js cmd()), plus RESET: a new audio context */
enum { SKR_C_RESET, SKR_C_RUN, SKR_C_VOL, SKR_C_PF, SKR_C_PM, SKR_C_MORPH, SKR_C_SNAP, SKR_C_PATCH, SKR_C_VERB, SKR_C_GLUE };

/* what a poll returns: this header, then `count` batches. Little-endian; native-bridge.js reads it. */
typedef struct {
    double frame;        /* a frame of the engine's timeline ... */
    double audible_ms;   /* ... and the host clock's time (ms) when it leaves the speaker */
    double rate;
    uint32_t count;
    uint32_t flags;      /* 1: a capture is ready */
} skr_host_header;
typedef struct {
    double f;            /* the frame after the batch's last one */
    float g;             /* the glue's gain */
    uint32_t has_ps;     /* a morph is on its way: ps holds the bars and knobs as they sound */
    float ps[68];
    float pts[SKR_HOST_BATCH_PTS];
} skr_host_batch;

typedef struct {         /* for the debug view; *_max values are since the last call */
    double load_max;     /* render time / the buffer's length */
    double lead_ms;      /* how far ahead of its host time the last buffer was rendered */
    uint32_t io_frames, late, gaps, dropped;   /* late: over the buffer's length; gaps: jumps in the sample time */
} skr_host_stats;

skr_host *skr_host_create(float rate);

/* ---- main thread ---- */
/* Stage a command; commit makes all the staged ones visible to the audio thread at once (they apply between two blocks).
 * false: the ring is full (the audio has stopped taking commands). */
bool skr_host_send(skr_host *h, int cmd, uint32_t off, const double *a, int n);
bool skr_host_send_patch(skr_host *h, const uint8_t *bytes, uint32_t n);
void skr_host_commit(skr_host *h);
/* only while nothing renders: apply what waits in the ring / set the rate for the next start (the sound fades in) */
void skr_host_flush(skr_host *h);
void skr_host_restart(skr_host *h, float rate);

/* Scope batches for the page. `latency`: seconds from a buffer's host time to the speaker. Returns the bytes written;
 * batches heard more than 0.25 s ago (the page was hidden) are left out. */
uint32_t skr_host_poll(skr_host *h, double latency, uint8_t *dst, uint32_t cap);
uint32_t skr_host_poll_size(uint32_t batches); /* bytes for that many */
bool skr_host_has_news(skr_host *h);          /* a batch or a capture is waiting */
void skr_host_ask(skr_host *h);               /* wake skr_host_wait at the next news */
void skr_host_wait(skr_host *h);              /* (its own thread) */

bool skr_host_cap_begin(skr_host *h, uint32_t frames);
const float *skr_host_cap_get(skr_host *h, uint32_t *frames, float *rate);   /* L then R, or 0 */
void skr_host_cap_free(skr_host *h);

void skr_host_get_stats(skr_host *h, skr_host_stats *out);
double skr_host_now(void);                    /* the host clock, seconds */

/* ---- audio thread ---- */
/* host_time: when the buffer's first frame plays, in host clock ticks (0: unknown) */
void skr_host_render(skr_host *h, uint64_t host_time, double sample_time, float *L, float *R, uint32_t n);
#endif
