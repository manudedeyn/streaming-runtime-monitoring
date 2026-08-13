/*
 * inh_driver.c — drive the inherited-attribute grammar through the speculative
 * clone and verify (a) the inherited tier threshold is evaluated correctly and
 * (b) the snapshot fires only at the true phrase boundary.
 */
#include "sla_tier.tab.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static volatile int g_snaps;

static int on_prefix(slapstate *ps, slapstate *completed, SLASTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_snaps++;          /* defer attribute capture to ctx->latest after the push */
    return 0;
}

static int push_tok(slapstate *ps, int tok, long long ts, long value, LCtx *ctx) {
    SLASTYPE v; memset(&v, 0, sizeof(v));
    v.event.ts = ts; v.event.value = value;
    SLALTYPE loc; memset(&loc, 0, sizeof(loc));
    return slapush_parse(ps, tok, &v, &loc, ctx);
}

int main(void) {
    long threshold = 100;
    long measures[] = { 40, 250, 90, 500, 75, 130, 100, 101 };
    int  K = (int)(sizeof(measures) / sizeof(measures[0]));

    int expected_breaches = 0;
    for (int i = 0; i < K; i++) if (measures[i] > threshold) expected_breaches++;

    slapstate *ps = slapstate_new();
    slapstate_set_prefix_callback(ps, on_prefix);
    LCtx ctx; memset(&ctx, 0, sizeof(ctx)); ctx.suppress_output = 1;

    g_snaps = 0;
    int premature = 0;
    long long ts = 1000;

    push_tok(ps, TIER, ts++, threshold, &ctx);
    if (g_snaps) premature = 1;
    for (int i = 0; i < K; i++) {
        push_tok(ps, MEASURE, ts++, measures[i], &ctx);
        if (g_snaps) premature = 1;          /* must NOT fire mid-phrase */
    }
    push_tok(ps, SESSION_END, ts++, 0, &ctx); /* boundary: snapshot expected here */

    printf("=== inherited-attribute feasibility probe (speculative clone) ===\n");
    printf("  threshold (inherited from TIER) : %ld\n", threshold);
    printf("  measures                        : %d events\n", K);
    printf("  snapshots fired                 : %d   (expected 1)\n", g_snaps);
    printf("  premature snapshot              : %s\n", premature ? "YES (BUG)" : "no");
    printf("  captured threshold              : %ld  (expected %ld)\n", ctx.latest.threshold, threshold);
    printf("  captured check count            : %d   (expected %d)\n", ctx.latest.checks, K);
    printf("  captured breaches               : %d   (expected %d)\n", ctx.latest.breaches, expected_breaches);
    printf("  complete flag                   : %d\n", ctx.latest.complete);

    int ok = (g_snaps == 1) && !premature
          && ctx.latest.threshold == threshold
          && ctx.latest.checks    == K
          && ctx.latest.breaches  == expected_breaches
          && ctx.latest.complete  == 1;

    printf("\n  RESULT: %s\n", ok
        ? "PASS - inherited attribute evaluated correctly AND snapshot fired at the boundary"
        : "FAIL");

    slapstate_delete(ps);
    return ok ? 0 : 1;
}
