/*
 * trace_bench.c — driver for the distributed-trace long-phrase case study.
 *
 * Compiled twice from the SAME source:
 *   -DMODE_INCREMENTAL : drives the custom speculative-clone parser. One push
 *                        per event; the skeleton auto-probes (clone + EOF)
 *                        after every shift and fires the callback at the
 *                        trace boundary. O(1) work per event, O(N) per trace.
 *   -DMODE_STOCK       : drives a stock-Bison parser with buffer-and-reparse.
 *                        After every event, re-parse the buffered-so-far
 *                        events through a fresh parser + appended EOF.
 *                        O(k) work per event, O(N^2) per trace.
 *
 * Both link against a parser generated from trace.y (api.prefix {tr}).
 * A trace of length N is: TRACE_START + (N-2) child spans + TRACE_END, with
 * every 10th child span an error span. N is argv[1]; the number of traces is
 * chosen so the total number of ARRIVING events is ~constant across the sweep
 * (argv[2], default 100000), making per-event cost directly comparable.
 *
 * Output is one machine-readable line per run; total_us_per_trace is the
 * quantity plotted in the thesis (linear for incremental, quadratic for stock).
 *
 * Portable: clock_gettime(CLOCK_MONOTONIC) + getrusage (macOS/Linux).
 */

#include "trace.tab.h"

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

static double peak_rss_mb(void) {
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
    return (double)ru.ru_maxrss / (1024.0 * 1024.0);
#else
    return (double)ru.ru_maxrss / 1024.0;
#endif
}

/* Token for position j in a trace of length n, plus its event payload. */
static inline int token_at(int j, int n) {
    if (j == 0)     return TRACE_START;
    if (j == n - 1) return TRACE_END;
    /* every 10th child span is an error span */
    return ((j % 10) == 0) ? SPAN_ERROR : SPAN_OK;
}

static inline int push_tok(trpstate *ps, int j, int n, long long base_ts, TrCtx *ctx) {
    TRSTYPE val;
    memset(&val, 0, sizeof(val));
    int tok = token_at(j, n);
    val.event.ts         = base_ts + j;
    val.event.latency_ms = 5 + (j % 7);                 /* synthetic per-span latency */
    val.event.is_error   = (tok == SPAN_ERROR) ? 1 : 0;
    TRLTYPE loc;
    memset(&loc, 0, sizeof(loc));
    return trpush_parse(ps, tok, &val, &loc, ctx);
}

#ifdef MODE_INCREMENTAL
static volatile int g_completed;
static int on_prefix(trpstate *ps, trpstate *completed, TRSTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_completed = 1;   /* defer attribute capture to after push returns */
    return 0;          /* keep the live parser running */
}

static long run_phrase(int n, long long base_ts, int *snap) {
    trpstate *ps = trpstate_new();
    trpstate_set_prefix_callback(ps, on_prefix);
    TrCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.suppress_output = 1;

    g_completed = 0;
    for (int j = 0; j < n; j++)
        push_tok(ps, j, n, base_ts, &ctx);

    *snap = g_completed && ctx.latest.complete && ctx.latest.n_spans == n - 2;
    trpstate_delete(ps);
    return n;   /* one push per event */
}
#endif

#ifdef MODE_STOCK
/* Stock buffer-and-reparse: after each event, re-parse the whole buffer + EOF
 * with a fresh parser. Returns total internal pushes; *snap set on accept. */
static long run_phrase(int n, long long base_ts, int *snap) {
    long pushes = 0;
    int accepted_at_end = 0;

    for (int k = 1; k <= n; k++) {          /* buffer grows 1..n */
        trpstate *ps = trpstate_new();
        TrCtx ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.suppress_output = 1;

        int rc = YYPUSH_MORE;
        for (int i = 0; i < k; i++) {
            rc = push_tok(ps, i, n, base_ts, &ctx);
            if (rc != YYPUSH_MORE) break;
        }
        if (rc == YYPUSH_MORE) {
            TRSTYPE eof; memset(&eof, 0, sizeof(eof));
            TRLTYPE loc; memset(&loc, 0, sizeof(loc));
            rc = trpush_parse(ps, 0, &eof, &loc, &ctx);  /* inject EOF */
        }

        pushes += k + 1;                    /* k buffered + 1 EOF */
        if (rc == 0 && k == n)
            accepted_at_end = (ctx.latest.complete && ctx.latest.n_spans == n - 2);
        trpstate_delete(ps);
    }

    *snap = accepted_at_end;
    return pushes;
}
#endif

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 50;          /* trace length (events) */
    long target_events = argc > 2 ? atol(argv[2]) : 100000;
    if (n < 3) n = 3;

    long m = target_events / n;                       /* traces */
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

    double elapsed_us         = t1 - t0;
    double ev_per_sec         = (double)total_events / elapsed_us * 1e6;
    double per_event_us       = elapsed_us / (double)total_events;
    double total_us_per_trace = elapsed_us / (double)m;   /* <-- plotted quantity */
    double multiplier         = (double)pushes / (double)total_events;

    printf("mode=%-13s N=%-4d traces=%-6ld events=%-8ld  "
           "throughput=%10.0f ev/s  per_event=%8.3f us  "
           "us_per_trace=%10.3f  pushes=%-10ld mult=%6.2fx  "
           "snaps=%ld/%ld  peak_rss=%.1f MB\n",
           mode, n, m, total_events,
           ev_per_sec, per_event_us, total_us_per_trace, pushes, multiplier,
           snaps, m, peak_rss_mb());

    if (snaps != m) {
        fprintf(stderr, "CORRECTNESS FAIL: %ld/%ld traces detected\n", snaps, m);
        return 1;
    }
    return 0;
}
