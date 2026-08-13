/*
 * bench_stream_baseline.c — Stock Bison + buffer-and-retry on a
 * continuous stream (no pre-segmented phrases).
 *
 * This is the honest baseline against the streaming variant. Stock Bison
 * cannot accept on anything but EOF, so to detect a phrase boundary in a
 * continuous event stream we have to buffer pending events and, after
 * every new event, re-parse the buffer with a fresh parser and an
 * appended EOF. If that re-parse accepts, the buffer was a complete
 * phrase; we emit it and clear the buffer. If it rejects, the buffer is
 * an incomplete prefix; we hold it and wait for the next event.
 *
 * Workload: one long stream of N concatenated happy-path order phrases
 * (no markers between phrases). Same total event count as the existing
 * bench_order benchmark (100,000 events), but presented as one
 * continuous stream instead of pre-cut 5-event chunks.
 *
 * Build:
 *   cl bench_stream_baseline.c generated_stock\mon.tab.c
 *
 * The numbers from this driver are the fair comparison against the
 * streaming variant for the streaming-monitoring problem: both have to
 * detect phrase boundaries in a stream where boundaries are not given
 * up front.
 */

#include "../generated_stock/mon.tab.h"

#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#pragma comment(lib, "psapi.lib")

/* ── Benchmark parameters ───────────────────────────────────────────── */
/* Same total events as bench_order: 20,000 phrases of 5 events. */
#define N_PHRASES           20000
#define N_EVENTS_PER_PHRASE 5
#define MAX_BUFFER          16     /* longest phrase in any grammar < 16 */

/* ── Timer ──────────────────────────────────────────────────────────── */
static double g_qpc_us;

static inline double now_us(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / g_qpc_us;
}

/* ── Buffered event ─────────────────────────────────────────────────── */
typedef struct BufEvent {
    int       token;
    int64_t   ts;
} BufEvent;

/*
 * try_parse_buffer: feed the entire buffer + EOF to a fresh stock-Bison
 * parser, return 1 if the parser accepted, 0 otherwise.
 *
 * This is the per-event work the stock-Bison stream baseline has to do.
 * The streaming variant does this once per event (one push); this
 * baseline does it once per event PLUS the cost of re-parsing every
 * previously-buffered event for the current phrase, plus parser
 * allocate/free.
 */
static int try_parse_buffer(const BufEvent *buf, int n,
                            const char *subject_id,
                            OrderAttrs *out_attrs)
{
    monpstate *ps = monpstate_new();
    if (!ps) return 0;

    MonCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.suppress_output = 1;

    int rc = YYPUSH_MORE;
    for (int i = 0; i < n; i++) {
        MONSTYPE val;
        memset(&val, 0, sizeof(val));
        strncpy(val.event.order_id, subject_id, sizeof(val.event.order_id) - 1);
        val.event.ts = buf[i].ts;

        MONLTYPE loc;
        memset(&loc, 0, sizeof(loc));

        rc = monpush_parse(ps, buf[i].token, &val, &loc, &ctx);
        if (rc != YYPUSH_MORE) goto done;
    }

    /* End with EOF to drive acceptance. */
    {
        MONSTYPE val;
        memset(&val, 0, sizeof(val));
        MONLTYPE loc;
        memset(&loc, 0, sizeof(loc));
        rc = monpush_parse(ps, 0, &val, &loc, &ctx);
    }

done:
    if (out_attrs) *out_attrs = ctx.latest_order;
    monpstate_delete(ps);
    return (rc == 0) ? 1 : 0;
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main(void) {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpc_us = (double)freq.QuadPart / 1000000.0;

    /* Happy-path token sequence for the order grammar. */
    const int phrase_tokens[N_EVENTS_PER_PHRASE] = {
        ORDER_CREATED,
        PAYMENT_AUTHORIZED,
        INVENTORY_RESERVED,
        SHIPMENT_CREATED,
        ORDER_COMPLETED
    };

    const int total_events = N_PHRASES * N_EVENTS_PER_PHRASE;

    printf("====================================================\n");
    printf("  STREAM baseline: stock GNU Bison + buffer-and-retry\n");
    printf("====================================================\n");
    printf("  Grammar         : order (continuous stream, no markers)\n");
    printf("  Phrases         : %d\n", N_PHRASES);
    printf("  Events/phrase   : %d\n", N_EVENTS_PER_PHRASE);
    printf("  Total events    : %d\n", total_events);
    printf("  Parser model    : fresh monpstate per re-parse attempt,\n");
    printf("                    buffer cleared on each accept\n");
    printf("  No EOF markers between phrases; the driver has to\n");
    printf("  detect phrase boundaries on its own.\n\n");

    /* Warm-up: drive a small number of phrases without measurement. */
    {
        BufEvent warm_buf[MAX_BUFFER];
        int      warm_n = 0;
        OrderAttrs attrs;
        for (int p = 0; p < 200; p++) {
            for (int j = 0; j < N_EVENTS_PER_PHRASE; j++) {
                warm_buf[warm_n].token = phrase_tokens[j];
                warm_buf[warm_n].ts    = (int64_t)(p * 1000 + j);
                warm_n++;
                if (try_parse_buffer(warm_buf, warm_n, "WARMUP", &attrs)) {
                    warm_n = 0;
                }
            }
        }
    }

    /* ── Measured run ───────────────────────────────────────────────── */
    printf("Measuring stream of %d events (%d phrases)...\n\n",
           total_events, N_PHRASES);

    BufEvent  buf[MAX_BUFFER];
    int       n_buf      = 0;
    int       n_accepted = 0;
    int       n_pushes   = 0;
    OrderAttrs attrs;

    double t0 = now_us();

    for (int p = 0; p < N_PHRASES; p++) {
        for (int j = 0; j < N_EVENTS_PER_PHRASE; j++) {
            if (n_buf >= MAX_BUFFER) {
                fprintf(stderr, "buffer overflow at phrase %d event %d\n", p, j);
                return 1;
            }
            buf[n_buf].token = phrase_tokens[j];
            buf[n_buf].ts    = (int64_t)(p * 1000 + j);
            n_buf++;

            /* Buffer-and-retry: try to parse what we have so far. */
            n_pushes += n_buf + 1;  /* +1 for the EOF push */
            if (try_parse_buffer(buf, n_buf, "STREAM-1", &attrs)) {
                n_accepted++;
                n_buf = 0;
            }
        }
    }

    double t1 = now_us();
    double elapsed_us = t1 - t0;

    /* ── Results ────────────────────────────────────────────────────── */
    double elapsed_ms  = elapsed_us / 1000.0;
    double ev_per_sec  = (double)total_events / elapsed_us * 1e6;
    double per_event_us = elapsed_us / (double)total_events;
    double per_push_us  = elapsed_us / (double)n_pushes;
    double per_phrase_us = elapsed_us / (double)n_accepted;

    PROCESS_MEMORY_COUNTERS pmc;
    SIZE_T peak_ws_kb = 0;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        peak_ws_kb = pmc.PeakWorkingSetSize / 1024;
    }

    printf("========== Results ==========\n");
    printf("  Total elapsed         : %10.2f ms\n", elapsed_ms);
    printf("  Total events          : %10d\n",      total_events);
    printf("  Phrases accepted      : %10d / %d\n", n_accepted, N_PHRASES);
    printf("  Total pushes (work)   : %10d\n",      n_pushes);
    printf("\n");
    printf("  Throughput            : %10.0f events/sec\n",  ev_per_sec);
    printf("\n");
    printf("  Per arriving event    : %10.3f us\n", per_event_us);
    printf("  Per internal push     : %10.3f us\n", per_push_us);
    printf("  Per accepted phrase   : %10.3f us\n", per_phrase_us);
    printf("\n");
    printf("  Re-parse multiplier   : %10.2fx  (vs 1 push/event)\n",
           (double)n_pushes / (double)total_events);
    printf("  Peak working set      : %10llu KB\n",
           (unsigned long long)peak_ws_kb);
    printf("=============================\n\n");

    printf("BENCH_SUMMARY mode=stream_baseline grammar=order phrases=%d "
           "events=%d throughput=%.0f per_event_us=%.3f "
           "per_phrase_us=%.3f reparse_multiplier=%.2f peak_ws_kb=%llu\n",
           N_PHRASES, total_events,
           ev_per_sec, per_event_us, per_phrase_us,
           (double)n_pushes / (double)total_events,
           (unsigned long long)peak_ws_kb);

    return 0;
}
