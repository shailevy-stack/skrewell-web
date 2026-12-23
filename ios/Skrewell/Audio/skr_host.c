#include "skr_host.h"
#include "skrewell.h"
#include "verb_fit.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#else
#include <time.h>
#endif

extern const skr_patch skr_bank1[];
_Static_assert(sizeof(skr_patch) == SKR_HOST_PATCH, "the page writes the patch as 440 bytes");
_Static_assert(sizeof(skr_host_header) == 32 && sizeof(skr_host_batch) == 16 + 68 * 4 + SKR_HOST_BATCH_PTS * 4, "native-bridge.js reads these");

#define NCMD 1024u       /* powers of 2 */
#define NBATCH 32u
#define BLK SKR_HOST_BLOCK

enum { C_CAP = 100 };
typedef struct { int c; uint32_t off; double a[7]; uint8_t bytes[SKR_HOST_PATCH]; } cmd_t;
typedef struct { double t; skr_host_batch b; } slot_t;      /* t: the host time (s) of frame b.f */
enum { CAP_FREE, CAP_FILLING, CAP_READY, CAP_DROPPED };

struct skr_host {
    skr_engine e;
    float rate;
    skr_verb verb;                           /* as the page set it (the engine's is fitted to the rate) */
    /* the worklet's own state (its numbers are doubles) */
    bool run;
    double gain, vol;
    /* audio thread */
    float eL[BLK], eR[BLK], scope[BLK * 2 * SKR_NV], bL[BLK], bR[BLK];
    uint32_t avail;                          /* rendered frames the last callback left over */
    double frame;                            /* frames rendered, playing or not: the timeline of the scope */
    double cb_t, cb_f;                       /* this callback: the host time of frame cb_f */
    double next_sample;
    float drop[SKR_HOST_BATCH_PTS];          /* where a batch goes when the ring is full */
    float *pts; uint32_t sn;
    float *cap; uint32_t cap_n, cap_i;
    /* commands: main -> audio */
    cmd_t cmds[NCMD];
    uint32_t cw_staged;
    _Atomic uint32_t cw, cr;
    /* batches: audio -> main */
    slot_t batches[NBATCH];
    _Atomic uint32_t bw, br;
    _Atomic int asked;
    /* the capture: main allocates and frees */
    float *cap_buf; uint32_t cap_len; float cap_rate;
    _Atomic int cap_st;
    /* stats */
    _Atomic uint32_t load_ppm, late, gaps, dropped, io_frames;
    _Atomic int32_t lead_us;
#ifdef __APPLE__
    dispatch_semaphore_t sem;
#endif
};

#ifdef __APPLE__
static double tick_s;
static double ticks_to_s(uint64_t t) { return (double)t * tick_s; }
static uint64_t ticks_now(void) { return mach_absolute_time(); }
#else
static double ticks_to_s(uint64_t t) { return (double)t * 1e-9; }
static uint64_t ticks_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
#endif
double skr_host_now(void) { return ticks_to_s(ticks_now()); }

static void engine_new(skr_host *h) { skr_init(&h->e, h->rate); h->e.p = skr_bank1[0]; h->verb = h->e.verb; }

skr_host *skr_host_create(float rate) {
#ifdef __APPLE__
    mach_timebase_info_data_t tb; mach_timebase_info(&tb);
    tick_s = (double)tb.numer / (double)tb.denom * 1e-9;
#endif
    skr_host *h = calloc(1, sizeof *h);
    if (!h) return 0;
    h->rate = rate; h->vol = 0.8; h->next_sample = -1;
    h->pts = h->batches[0].b.pts;
    engine_new(h);
#ifdef __APPLE__
    h->sem = dispatch_semaphore_create(0);
#endif
    return h;
}

/* ---------- commands ---------- */
static cmd_t *stage(skr_host *h, int c) {
    if (h->cw_staged - atomic_load_explicit(&h->cr, memory_order_acquire) >= NCMD) return 0;
    cmd_t *m = &h->cmds[h->cw_staged++ % NCMD];
    m->c = c; m->off = 0; memset(m->a, 0, sizeof m->a);
    return m;
}
bool skr_host_send(skr_host *h, int c, uint32_t off, const double *a, int n) {
    if (c == SKR_C_PF && (off > SKR_HOST_PATCH - 4 || off % 4)) return true;       /* (outside the patch: ignored) */
    cmd_t *m = stage(h, c);
    if (!m) return false;
    m->off = off;
    for (int i = 0; i < n && i < 7; i++) m->a[i] = a[i];
    return true;
}
bool skr_host_send_patch(skr_host *h, const uint8_t *bytes, uint32_t n) {
    if (n != SKR_HOST_PATCH) return true;
    cmd_t *m = stage(h, SKR_C_PATCH);
    if (!m) return false;
    memcpy(m->bytes, bytes, n);
    return true;
}
void skr_host_commit(skr_host *h) { atomic_store_explicit(&h->cw, h->cw_staged, memory_order_release); }

static void apply(skr_host *h, const cmd_t *m) {
    const double *a = m->a;
    skr_engine *e = &h->e;
    switch (m->c) {
    case SKR_C_RESET:
        engine_new(h);
        h->run = false; h->gain = 0; h->vol = 0.8;
        if (h->cap) { h->cap = 0; atomic_store_explicit(&h->cap_st, CAP_DROPPED, memory_order_release); }
        break;
    case SKR_C_RUN: h->run = a[0] != 0; break;
    case SKR_C_VOL: h->vol = a[0]; break;
    case SKR_C_PF: { float x = (float)a[0]; memcpy((uint8_t *)&e->p + m->off, &x, 4); break; }
    case SKR_C_PM: e->p.mode = (uint8_t)(a[0] < 0 ? 0 : a[0] > 2 ? 2 : a[0]); break;
    case SKR_C_MORPH: skr_morph(e, (float)a[0]); break;
    case SKR_C_SNAP: skr_snap(e); break;
    case SKR_C_PATCH: memcpy(&e->p, m->bytes, SKR_HOST_PATCH); if (e->p.mode > 2) e->p.mode = 2; break;
    case SKR_C_VERB: h->verb = (skr_verb){(float)a[0], (float)a[1], (float)a[2], (float)a[3], (float)a[4], (float)a[5], (uint8_t)(a[6] != 0)}; e->verb = verb_fit(h->verb, h->rate); break;
    case SKR_C_GLUE: e->glue = (skr_glue){(float)a[0], (float)a[1], 10.f, (float)a[2], (float)a[3], (float)a[4]}; break;
    case C_CAP: h->cap = h->cap_buf; h->cap_n = h->cap_len; h->cap_i = 0; h->cap_rate = h->rate; break;
    }
}
static void take_commands(skr_host *h) {
    uint32_t r = atomic_load_explicit(&h->cr, memory_order_relaxed), w = atomic_load_explicit(&h->cw, memory_order_acquire);
    while (r != w) apply(h, &h->cmds[r++ % NCMD]);
    atomic_store_explicit(&h->cr, r, memory_order_release);
}
void skr_host_flush(skr_host *h) { take_commands(h); }

void skr_host_restart(skr_host *h, float rate) {
    take_commands(h);
    if (rate != h->rate) {                   /* everything set stays; what sounds (delays, reverb) is rate-bound and starts empty */
        skr_patch p = h->e.p; skr_glue g = h->e.glue;
        h->rate = rate;
        skr_init(&h->e, rate);
        h->e.p = p; h->e.verb = verb_fit(h->verb, rate); h->e.glue = g;
        if (h->cap) { h->cap = 0; atomic_store_explicit(&h->cap_st, CAP_DROPPED, memory_order_release); }
    }
    h->gain = 0; h->avail = 0; h->next_sample = -1;
}

/* ---------- the render ---------- */
static void news(skr_host *h) {
    if (!atomic_exchange(&h->asked, 0)) return;
#ifdef __APPLE__
    dispatch_semaphore_signal(h->sem);
#endif
}

/* one block: worklet.js process(), step by step */
static void block(skr_host *h) {
    const uint32_t n = BLK;
    take_commands(h);
    h->frame += n;
    if (!h->run && h->gain < 1e-4) {
        h->gain = 0;
        memset(h->bL, 0, sizeof h->bL); memset(h->bR, 0, sizeof h->bR);
        return;
    }
    skr_render(&h->e, h->eL, h->eR, n, h->scope);
    const double tgt = h->run ? 1 : 0;
    for (uint32_t i = 0; i < n; i++) {
        h->gain += (tgt - h->gain) * 0.002;
        const double g = h->gain * h->vol;
        h->bL[i] = (float)(h->eL[i] * g); h->bR[i] = (float)(h->eR[i] * g);
    }
    if (h->cap) {
        uint32_t k = h->cap_n - h->cap_i; if (k > n) k = n;
        memcpy(h->cap + h->cap_i, h->bL, k * sizeof(float));
        memcpy(h->cap + h->cap_n + h->cap_i, h->bR, k * sizeof(float));
        h->cap_i += k;
        if (h->cap_i >= h->cap_n) { h->cap = 0; atomic_store_explicit(&h->cap_st, CAP_READY, memory_order_release); news(h); }
    }
    for (uint32_t i = 0; i < n; i += 2) { memcpy(h->pts + h->sn, h->scope + i * 16, 16 * sizeof(float)); h->sn += 16; }
    if (h->sn >= SKR_HOST_BATCH_PTS) {
        h->sn = 0;
        uint32_t w = atomic_load_explicit(&h->bw, memory_order_relaxed);
        if (h->pts != h->drop) {
            slot_t *s = &h->batches[w % NBATCH];
            s->t = h->cb_t + (h->frame - h->cb_f) / h->rate;
            s->b.f = h->frame;
            s->b.g = h->e.gl_gain;
            s->b.has_ps = h->e.morph_len > 0.f;
            if (s->b.has_ps) memcpy(s->b.ps, &h->e.ps.bars[0][0], sizeof s->b.ps);
            atomic_store_explicit(&h->bw, ++w, memory_order_release);
            news(h);
        } else atomic_fetch_add_explicit(&h->dropped, 1, memory_order_relaxed);
        h->pts = w - atomic_load_explicit(&h->br, memory_order_acquire) < NBATCH ? h->batches[w % NBATCH].b.pts : h->drop;
    }
}

void skr_host_render(skr_host *h, uint64_t host_time, double sample_time, float *L, float *R, uint32_t n) {
    const uint64_t t0 = ticks_now();
    const double now = ticks_to_s(t0), len = (double)n / h->rate;
    h->cb_t = host_time ? ticks_to_s(host_time) : now + len;
    h->cb_f = h->frame - h->avail;
    if (h->next_sample >= 0 && (sample_time - h->next_sample > 0.5 || sample_time - h->next_sample < -0.5)) atomic_fetch_add_explicit(&h->gaps, 1, memory_order_relaxed);
    h->next_sample = sample_time + n;
    for (uint32_t i = 0; i < n;) {
        if (!h->avail) { block(h); h->avail = BLK; }
        uint32_t k = n - i < h->avail ? n - i : h->avail;
        memcpy(L + i, h->bL + (BLK - h->avail), k * sizeof(float));
        memcpy(R + i, h->bR + (BLK - h->avail), k * sizeof(float));
        h->avail -= k; i += k;
    }
    const double load = (ticks_to_s(ticks_now()) - now) / (len > 0 ? len : 1);
    const uint32_t ppm = load < 1000 ? (uint32_t)(load * 1e6) : 1000000000u;
    if (ppm > atomic_load_explicit(&h->load_ppm, memory_order_relaxed)) atomic_store_explicit(&h->load_ppm, ppm, memory_order_relaxed);
    if (load > 1) atomic_fetch_add_explicit(&h->late, 1, memory_order_relaxed);
    atomic_store_explicit(&h->io_frames, n, memory_order_relaxed);
    atomic_store_explicit(&h->lead_us, (int32_t)((h->cb_t - now) * 1e6), memory_order_relaxed);
}

/* ---------- to the page ---------- */
bool skr_host_has_news(skr_host *h) {
    return atomic_load_explicit(&h->bw, memory_order_acquire) != atomic_load_explicit(&h->br, memory_order_relaxed)
        || atomic_load_explicit(&h->cap_st, memory_order_acquire) == CAP_READY;
}
void skr_host_ask(skr_host *h) { atomic_store(&h->asked, 1); if (skr_host_has_news(h)) news(h); }   /* (news that came just before the ask) */
void skr_host_wait(skr_host *h) {
#ifdef __APPLE__
    dispatch_semaphore_wait(h->sem, DISPATCH_TIME_FOREVER);
#else
    (void)h;
#endif
}

uint32_t skr_host_poll_size(uint32_t batches) { return (uint32_t)(sizeof(skr_host_header) + batches * sizeof(skr_host_batch)); }
uint32_t skr_host_poll(skr_host *h, double latency, uint8_t *dst, uint32_t cap) {
    skr_host_header hd = {0, 0, h->rate, 0, atomic_load_explicit(&h->cap_st, memory_order_acquire) == CAP_READY};
    uint32_t r = atomic_load_explicit(&h->br, memory_order_relaxed), w = atomic_load_explicit(&h->bw, memory_order_acquire), at = sizeof hd;
    const double now = skr_host_now();
    if (cap < sizeof hd) return 0;
    while (r != w && at + sizeof(skr_host_batch) <= cap) {
        const slot_t *s = &h->batches[r++ % NBATCH];
        if (s->t + latency < now - 0.25) continue;
        memcpy(dst + at, &s->b, sizeof s->b);
        at += sizeof s->b;
        hd.count++; hd.frame = s->b.f; hd.audible_ms = (s->t + latency) * 1000;
    }
    atomic_store_explicit(&h->br, r, memory_order_release);
    memcpy(dst, &hd, sizeof hd);
    return at;
}

/* ---------- the capture ---------- */
void skr_host_cap_free(skr_host *h) {
    if (atomic_load_explicit(&h->cap_st, memory_order_acquire) == CAP_FILLING) return;
    free(h->cap_buf); h->cap_buf = 0;
    atomic_store(&h->cap_st, CAP_FREE);
}
bool skr_host_cap_begin(skr_host *h, uint32_t frames) {
    if (!frames || frames > 192000u * 30 || atomic_load_explicit(&h->cap_st, memory_order_acquire) == CAP_FILLING) return false;
    skr_host_cap_free(h);
    float *b = calloc((size_t)frames * 2, sizeof(float));
    if (!b) return false;
    h->cap_buf = b; h->cap_len = frames;
    atomic_store(&h->cap_st, CAP_FILLING);
    if (!stage(h, C_CAP)) { atomic_store(&h->cap_st, CAP_DROPPED); skr_host_cap_free(h); return false; }
    return true;
}
const float *skr_host_cap_get(skr_host *h, uint32_t *frames, float *rate) {
    if (atomic_load_explicit(&h->cap_st, memory_order_acquire) != CAP_READY) return 0;
    *frames = h->cap_len; *rate = h->cap_rate;
    return h->cap_buf;
}

void skr_host_get_stats(skr_host *h, skr_host_stats *o) {
    o->load_max = atomic_exchange_explicit(&h->load_ppm, 0, memory_order_relaxed) * 1e-6;
    o->lead_ms = atomic_load_explicit(&h->lead_us, memory_order_relaxed) * 1e-3;
    o->io_frames = atomic_load_explicit(&h->io_frames, memory_order_relaxed);
    o->late = atomic_load_explicit(&h->late, memory_order_relaxed);
    o->gaps = atomic_load_explicit(&h->gaps, memory_order_relaxed);
    o->dropped = atomic_load_explicit(&h->dropped, memory_order_relaxed);
}
