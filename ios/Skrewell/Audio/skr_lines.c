#include "skr_lines.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* the page's numbering of what a line can move (src/app.html) */
enum { P_KNOB0 = 64, P_MODE = 68, P_VERB0 = 69, P_GLUE0 = 73, P_HICUT = 77, P_N = 78, NLINES = 8, REC_MAX = 8000 };
enum { OFF_BAR = 4, OFF_KNOB = 260 };

typedef struct { double t; float v; uint8_t id, k; } ev_t;

struct skr_lines {
    bool on;
    int nl;
    double tau, t0, c0, len[NLINES], off[NLINES];
    uint8_t cyc[NLINES], has[P_N];
    double first[NLINES][P_N];
    float base[P_N];                       /* the page's values when it handed over (pget) */
    float verb[4], hicut, insert, ratio, glue[4], damp;
    int nev;
    ev_t ev[REC_MAX];
    /* playing */
    bool primed;
    double last[NLINES], tPlay;
    float lv[NLINES][P_N], sm[P_N], out[P_N], tg[P_N];
    int8_t src[P_N];
    uint8_t gl[P_N];
};

skr_lines *skr_lines_create(void) { return calloc(1, sizeof(skr_lines)); }
void skr_lines_stop(skr_lines *L) { L->on = false; }
bool skr_lines_active(const skr_lines *L) { return L->on; }

static float clamp01(double x) { return x < 0 ? 0.f : x > 1 ? 1.f : (float)x; }

/* layout: on, nl, tau, t0, c0, P_N, len[8], off[8], cyc[8], base[P_N], has[P_N], first[8][P_N],
 *         verb[4], hicut, insert, ratio, glue[4], damp, nev, then nev x (t, id, v 0..65535, k) */
bool skr_lines_load(skr_lines *L, const double *a, uint32_t n) {
    const uint32_t head = 6 + 3 * NLINES + 2 * P_N + NLINES * P_N + 12 + 1;
    if (n < head || a[0] != 1 || a[5] != P_N) return false;
    const int nl = (int)a[1];
    if (nl < 1 || nl > NLINES) return false;
    const int nev = (int)a[head - 1];
    if (nev < 0 || nev > REC_MAX || n < head + 4u * (uint32_t)nev) return false;
    memset(L, 0, sizeof *L);
    const double *p = a;
    L->nl = nl; L->tau = a[2]; L->t0 = a[3]; L->c0 = a[4]; p += 6;
    for (int k = 0; k < NLINES; k++) L->len[k] = *p++;
    for (int k = 0; k < NLINES; k++) L->off[k] = *p++;
    for (int k = 0; k < NLINES; k++) L->cyc[k] = (uint8_t)*p++;
    for (int i = 0; i < P_N; i++) L->base[i] = (float)*p++;
    for (int i = 0; i < P_N; i++) L->has[i] = (uint8_t)*p++;
    for (int k = 0; k < NLINES; k++) for (int i = 0; i < P_N; i++) L->first[k][i] = *p++;
    for (int i = 0; i < 4; i++) L->verb[i] = (float)*p++;
    L->hicut = (float)*p++; L->insert = (float)*p++; L->ratio = (float)*p++;
    for (int i = 0; i < 4; i++) L->glue[i] = (float)*p++;
    L->damp = (float)*p++;
    p++;                                    /* nev */
    for (int i = 0; i < nev; i++, p += 4) {
        int id = (int)p[1], k = (int)p[3];
        if (id < 0 || id >= P_N || k < 0 || k >= nl) continue;
        ev_t *e = &L->ev[L->nev++];
        e->t = p[0]; e->id = (uint8_t)id; e->v = (float)(p[2] / 65535.0); e->k = (uint8_t)k;
    }
    L->on = true;
    return true;
}

/* ---- the page's functions, one by one ---- */
static double cycLen(const skr_lines *L) {
    double C = 0;
    for (int k = 0; k < L->nl; k++) if (L->cyc[k] && L->len[k] > C) C = L->len[k];
    return C > 0 ? C : 100;
}
static double cycPos(const skr_lines *L, double t) { const double C = cycLen(L), d = t - L->c0; return fmod(fmod(d, C) + C, C); }
static double linePos(const skr_lines *L, int k, double t) {
    if (L->cyc[k]) return cycPos(L, t);
    const double Ln = L->len[k] > 0 ? L->len[k] : 100, d = t - L->t0;
    return fmod(fmod(d, Ln) + Ln - fmod(L->off[k], Ln), Ln);
}
static bool lineOver(const skr_lines *L, int k, int id) { return (L->has[id] & ((1 << k) - 1)) != 0; }
static bool lineActive(const skr_lines *L, int k, int id, double t) {
    if (!lineOver(L, k, id)) return true;
    const double p = linePos(L, k, t);
    return p >= L->first[k][id] && p <= L->len[k];
}
static float linesValue(const skr_lines *L, int id, double t, int *src) {
    for (int k = L->nl - 1; k >= 0; k--) if ((L->has[id] >> k & 1) && lineActive(L, k, id, t)) { *src = k; return L->lv[k][id]; }
    *src = -1;
    return L->base[id];
}
static void lineSeek(skr_lines *L, int k, double pos) {
    for (int i = 0; i < L->nev; i++) { const ev_t *e = &L->ev[i]; if (e->k == k && e->t <= pos) L->lv[k][e->id] = e->v; }
    L->last[k] = pos;
}

int skr_lines_tick_to(skr_lines *L, double t, skr_lines_out out, void *u) {
    if (!L->on) return 0;
    int sent = 0;
    if (!L->primed) {                       /* the page's loopLoad / recRestart: each line where it is now */
        for (int k = 0; k < L->nl; k++) lineSeek(L, k, linePos(L, k, t));
        for (int id = 0; id < P_N; id++) {
            int s; L->sm[id] = L->has[id] ? clamp01(linesValue(L, id, t, &s)) : 0;
            L->src[id] = L->has[id] ? (int8_t)s : -1; L->tg[id] = L->sm[id]; L->out[id] = -1; L->gl[id] = 0;
        }
        L->tPlay = t; L->primed = true;
    }
    bool wrapped[NLINES] = {0};
    for (int k = 0; k < L->nl; k++) {
        const double pos = linePos(L, k, t), last = L->last[k];
        wrapped[k] = last >= 0 && pos < last;
        for (int i = 0; i < L->nev; i++) {
            const ev_t *e = &L->ev[i];
            if (e->k != k) continue;
            const bool inw = pos >= last ? (e->t > last && e->t <= pos) : (e->t > last || e->t <= pos);
            if (inw) L->lv[k][e->id] = e->v;
        }
        L->last[k] = pos;
    }
    double dt = t - L->tPlay; if (dt > 100) dt = 100;
    const double kk = L->tau > 1 ? 1 - exp(-dt / L->tau) : 1;
    L->tPlay = t;
    for (int id = 0; id < P_N; id++) {
        if (!L->has[id]) continue;
        int src; const float target = clamp01(linesValue(L, id, t, &src));
        if (src != L->src[id] || (src >= 0 && wrapped[src])) L->gl[id] = 1;
        else if (fabsf(target - L->tg[id]) > 1e-6f) L->gl[id] = 0;
        L->src[id] = (int8_t)src; L->tg[id] = target;
        if (L->gl[id] && kk < 1) { L->sm[id] += (float)((target - L->sm[id]) * kk); if (fabsf(target - L->sm[id]) < 0.002f) L->gl[id] = 0; }
        else { L->sm[id] = target; L->gl[id] = 0; }
        const float v = L->sm[id];
        if (fabsf(v - L->out[id]) > 1e-5f) { out(u, id, v); L->out[id] = v; sent++; }
    }
    return sent;
}

/* ---- to the engine: what the page's papply() posts ---- */
typedef struct { skr_lines *L; skr_host *h; bool verb, glue; int n; } sink_t;
static double cutHz(double x) { return 20 * pow(1000, x); }
static void to_engine(void *u, int id, float v) {
    sink_t *s = u; skr_lines *L = s->L; double a[7];
    if (id < P_KNOB0) { a[0] = v; skr_host_send(s->h, SKR_C_PF, OFF_BAR + id * 4, a, 1); s->n++; }
    else if (id < P_MODE) { a[0] = v; skr_host_send(s->h, SKR_C_PF, OFF_KNOB + (id - P_KNOB0) * 4, a, 1); s->n++; }
    else if (id == P_MODE) { a[0] = round(v * 2); skr_host_send(s->h, SKR_C_PM, 0, a, 1); s->n++; }
    else if (id < P_GLUE0) { L->verb[id - P_VERB0] = v; s->verb = true; }
    else if (id < P_HICUT) { L->glue[id - P_GLUE0] = v; s->glue = true; }
    else { L->hicut = v; s->verb = true; }
}
int skr_lines_tick(skr_lines *L, skr_host *h, double t_ms) {
    sink_t s = { L, h, false, false, 0 };
    skr_lines_tick_to(L, t_ms, to_engine, &s);
    if (s.verb) {                           /* verbApply() */
        double a[7] = { L->verb[0], L->verb[1], L->damp, L->verb[3], L->verb[2] <= 0.002 ? 0 : cutHz(L->verb[2]),
                        L->hicut >= 0.998 ? 0 : cutHz(L->hicut), L->insert ? 1 : 0 };
        skr_host_send(h, SKR_C_VERB, 0, a, 7); s.n++;
    }
    if (s.glue) {                           /* glueApply() */
        double a[5] = { L->glue[0] * -36.0, L->ratio, 50 * pow(2, L->glue[2] * 4.3219), L->glue[1] * 18.0, L->glue[3] };
        skr_host_send(h, SKR_C_GLUE, 0, a, 5); s.n++;
    }
    if (s.n) skr_host_commit(h);
    return s.n;
}
