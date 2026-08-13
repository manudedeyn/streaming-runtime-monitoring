/*
 * bench_driver.c — shared driver for the long-phrase reparse-cost scenario.
 *
 * Compiled twice from the SAME source:
 *   -DMODE_INCREMENTAL : drives the custom speculative-clone parser. One push
 *                        per event; the skeleton auto-probes (clone + EOF)
 *                        after every shift and fires the callback at the
 *                        phrase boundary. O(1) work per event.
 *   -DMODE_STOCK       : drives a stock-Bison parser with buffer-and-retry.
 *                        After every event, re-parse the buffered-so-far
 *                        events through a fresh parser + appended EOF.
 *                        O(k) work per event, O(N^2) per phrase.
 *
 * Both link against a parser generated from session.y (api.prefix {ph}).
 * Workload: M phrases, each of length N = SESSION_START + (N-2)*ACTION +
 * SESSION_END. N is argv[1]; the number of phrases is chosen so the total
 * number of ARRIVING events is ~constant across the sweep (argv[2], default
 * 100000), making per-event cost directly comparable across N.
 *
 * Portable: clock_gettime(CLOCK_MONOTONIC) + getrusage (macOS/Linux), no
 * Windows dependencies.
 */

#include "session.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/resource.h>

static double now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

/* ru_maxrss is bytes on macOS, kilobytes on Linux. */
static double peak_rss_mb(void) {
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
    return (double)ru.ru_maxrss / (1024.0 * 1024.0);
#else
    return (double)ru.ru_maxrss / 1024.0;
#endif
}

static inline int push_tok(phpstate *ps, int tok, long long ts, PhCtx *ctx) {
    PHSTYPE val;
    memset(&val, 0, sizeof(val));
    val.event.ts = ts;
    PHLTYPE loc;
    memset(&loc, 0, sizeof(loc));
    return phpush_parse(ps, tok, &val, &loc, ctx);
}

static inline int token_at(int j, int n) {
    if (j == 0)     return SESSION_START;
    if (j == n - 1) return SESSION_END;
    return ACTION;
}

#ifdef MODE_INCREMENTAL
static volatile int g_completed;
static int on_prefix(phpstate *ps, phpstate *completed, PHSTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_completed = 1;   /* defer attribute capture to after push returns */
    return 0;          /* keep the live parser running */
}

/* Incremental: one fresh parser per phrase, one push per event, the skeleton
 * probes after each shift. Returns pushes done; *snap set if completion seen. */
static long run_phrase(int n, long long base_ts, int *snap) {
    phpstate *ps = phpstate_new();
    phpstate_set_prefix_callback(ps, on_prefix);
    PhCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.suppress_output = 1;

    g_completed = 0;
    for (int j = 0; j < n; j++)
        push_tok(ps, token_at(j, n), base_ts + j, &ctx);

    *snap = g_completed && ctx.latest.complete && ctx.latest.n_actions == n - 2;
    phpstate_delete(ps);
    return n;   /* one push per event */
}
#endif

#ifdef MODE_STOCK
/* Stock buffer-and-retry: after each event, re-parse the whole buffer + EOF
 * with a fresh parser. Returns total internal pushes; *snap set on accept. */
static long run_phrase(int n, long long base_ts, int *snap) {
    long pushes = 0;
    int accepted_at_end = 0;

    for (int k = 1; k <= n; k++) {          /* buffer grows 1..n */
        phpstate *ps = phpstate_new();
        PhCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.suppress_output = 1;

        int rc = YYPUSH_MORE;
        for (int i = 0; i < k; i++) {
            rc = push_tok(ps, token_at(i, n), base_ts + i, &ctx);
            if (rc != YYPUSH_MORE) break;
        }
        if (rc == YYPUSH_MORE)
            rc = push_tok(ps, 0, 0, &ctx);  /* inject EOF to drive acceptance */

        pushes += k + 1;                    /* k buffered + 1 EOF */
        if (rc == 0 && k == n)
            accepted_at_end = (ctx.latest.complete && ctx.latest.n_actions == n - 2);
        phpstate_delete(ps);
    }

    *snap = accepted_at_end;
    return pushes;
}
#endif

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 50;          /* phrase length */
    long target_events = argc > 2 ? atol(argv[2]) : 100000;
    if (n < 3) n = 3;

    long m = target_events / n;                       /* phrases */
    if (m < 1) m = 1;
    long total_events = m * (long)n;

#if defined(MODE_INCREMENTAL)
    const char *mode = "incremental";
#elif defined(MODE_STOCK)
    const char *mode = "stock_reparse";
#else
#   error "define MODE_INCREMENTAL or MODE_STOCK"
#endif

    /* Warm-up. */
    {
        int snap;
        long warm = m < 50 ? m : 50;
        for (long p = 0; p < warm; p++)
            run_phrase(n, (long long)p * 1000000LL, &snap);
    }

    long pushes = 0;
    long snaps = 0;
    int snap;

    double t0 = now_us();
    for (long p = 0; p < m; p++) {
        pushes += run_phrase(n, (long long)p * 1000000LL, &snap);
        snaps += snap;
    }
    double t1 = now_us();

    double elapsed_us   = t1 - t0;
    double ev_per_sec   = (double)total_events / elapsed_us * 1e6;
    double per_event_us = elapsed_us / (double)total_events;
    double multiplier   = (double)pushes / (double)total_events;

    printf("mode=%-13s N=%-4d phrases=%-6ld events=%-8ld  "
           "throughput=%10.0f ev/s  per_event=%8.3f us  "
           "pushes=%-10ld mult=%6.2fx  snaps=%ld/%ld  peak_rss=%.1f MB\n",
           mode, n, m, total_events,
           ev_per_sec, per_event_us, pushes, multiplier,
           snaps, m, peak_rss_mb());

    if (snaps != m) {
        fprintf(stderr, "CORRECTNESS FAIL: %ld/%ld phrases detected\n", snaps, m);
        return 1;
    }
    return 0;
}
