#include <stdio.h>
#include <stdlib.h>
#include "skr_lines.h"
static int tick; static FILE *o;
static void out(void *u, int id, float v) { (void)u; fprintf(o, "%d %d %.6f\n", tick, id, v); }
int main(int c, char **a) {   /* lt snapshot.txt times.txt out.txt */
  FILE *f = fopen(a[1], "r"); static double s[40000]; unsigned n = 0; while (n < 40000 && fscanf(f, "%lf", &s[n]) == 1) n++; fclose(f);
  skr_lines *L = skr_lines_create(); if (!skr_lines_load(L, s, n)) { puts("load failed"); return 1; }
  f = fopen(a[2], "r"); o = fopen(a[3], "w"); double t; tick = 0;
  while (fscanf(f, "%lf", &t) == 1) { skr_lines_tick_to(L, t, out, 0); tick++; }
  fclose(o); return 0; }
bool skr_host_send(skr_host *h, int cmd, uint32_t off, const double *a, int n) { (void)h; (void)cmd; (void)off; (void)a; (void)n; return true; }
void skr_host_commit(skr_host *h) { (void)h; }
