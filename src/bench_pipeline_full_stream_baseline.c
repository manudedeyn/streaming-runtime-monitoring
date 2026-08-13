/*
 * bench_pipeline_full_stream_baseline.c — Stock Bison + buffer-and-retry on
 * a continuous stream of extended pipeline phrases (21 events each, no
 * pre-segmentation).
 *
 * This is the honest comparison against the streaming variant on the
 * extended pipeline workload. Stock Bison only accepts on EOF, so to detect
 * phrase boundaries in a continuous event stream we buffer pending events
 * and, after every new event, re-parse the buffer with a fresh parser and
 * an appended EOF. If that re-parse accepts, the buffer was a complete
 * phrase; we emit it and clear the buffer. If it rejects, the buffer is
 * an incomplete prefix; we hold it and wait for the next event.
 *
 * Per arriving event, this buffer-and-retry approach has to push n_buf + 1
 * tokens through a freshly-allocated parser, where n_buf grows from 1 to
 * the phrase length N over the course of one phrase. The re-parse
 * multiplier (internal pushes / arriving events) grows linearly with N:
 *
 *   N =  5 events (short pipeline) :  multiplier ~ 4.0x
 *   N = 21 events (this driver)    :  multiplier ~ 11.5x
 *
 * Workload: one long stream of N_PHRASES concatenated happy-path 21-event
 * pipeline phrases (no markers between phrases).
 *
 * Build:
 *   cl bench_pipeline_full_stream_baseline.c generated_stock/pipeline_full.tab.c
 */

#include "../generated_stock/pipeline_full.tab.h"

#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#pragma comment(lib, "psapi.lib")

/* ── Benchmark parameters ───────────────────────────────────────────── */
/* Roughly the same total event count as bench_stream_baseline.exe:
   20,000 phrases * 5 events = 100,000 events for the order grammar.
   Here we use 5,000 phrases * 21 events = 105,000 events. */
#define N_PHRASES            5000
#define N_EVENTS_PER_PHRASE    21
#define MAX_BUFFER             32   /* longest phrase < 32                 */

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
 */
static int try_parse_buffer(const BufEvent *buf, int n,
                            const char *subject_id,
                            PipelineFullAttrs *out_attrs)
{
    pipfpstate *ps = pipfpstate_new();
    if (!ps) return 0;

    PipFullCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.suppress_output = 1;

    int rc = YYPUSH_MORE;
    for (int i = 0; i < n; i++) {
        PIPFSTYPE val;
        memset(&val, 0, sizeof(val));
        strncpy(val.event.pipeline_id, subject_id, sizeof(val.event.pipeline_id) - 1);
        val.event.ts = buf[i].ts;

        PIPFLTYPE loc;
        memset(&loc, 0, sizeof(loc));

        rc = pipfpush_parse(ps, buf[i].token, &val, &loc, &ctx);
        if (rc != YYPUSH_MORE) goto done;
    }

    /* End with EOF to drive acceptance. */
    {
        PIPFSTYPE val;
        memset(&val, 0, sizeof(val));
        PIPFLTYPE loc;
        memset(&loc, 0, sizeof(loc));
        rc = pipfpush_parse(ps, 0, &val, &loc, &ctx);
    }

done:
    if (out_attrs) *out_attrs = ctx.latest_pipeline;
    pipfpstate_delete(ps);
    return (rc == 0) ? 1 : 0;
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main(void) {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpc_us = (double)freq.QuadPart / 1000000.0;

    const int phrase_tokens[N_EVENTS_PER_PHRASE] = {
        BUILD_STARTED,
        CHECKOUT_STARTED,            CHECKOUT_COMPLETED,
        DEPS_INSTALL_STARTED,        DEPS_INSTALL_COMPLETED,
        COMPILE_STARTED,             COMPILE_COMPLETED,
        UNIT_TESTS_STARTED,          UNIT_TESTS_COMPLETED,
        INTEGRATION_TESTS_STARTED,   INTEGRATION_TESTS_COMPLETED,
        LINT_STARTED,                LINT_COMPLETED,
        SECURITY_SCAN_STARTED,       SECURITY_SCAN_COMPLETED,
        ARTIFACT_BUILD_STARTED,      ARTIFACT_BUILD_COMPLETED,
        DEPLOY_STARTED,              DEPLOY_COMPLETED,
        SMOKE_TEST_STARTED,          SMOKE_TEST_COMPLETED
    };

    const int total_events = N_PHRASES * N_EVENTS_PER_PHRASE;

    printf("========================================================\n");
    printf("  STREAM baseline: stock GNU Bison + buffer-and-retry   \n");
    printf("========================================================\n");
    printf("  Grammar         : pipeline_full (continuous stream, no markers)\n");
    printf("  Phrases         : %d\n", N_PHRASES);
    printf("  Events/phrase   : %d\n", N_EVENTS_PER_PHRASE);
    printf("  Total events    : %d\n", total_events);
    printf("  Parser model    : fresh pipfpstate per re-parse attempt,\n");
    printf("                    buffer cleared on each accept\n");
    printf("  No EOF markers between phrases; the driver has to\n");
    printf("  detect phrase boundaries on its own.\n\n");

    /* Warm-up. */
    {
        BufEvent warm_buf[MAX_BUFFER];
        int      warm_n = 0;
        PipelineFullAttrs attrs;
        for (int p = 0; p < 50; p++) {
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

    printf("Measuring stream of %d events (%d phrases)...\n\n",
           total_events, N_PHRASES);

    BufEvent  buf[MAX_BUFFER];
    int       n_buf      = 0;
    int       n_accepted = 0;
    long long n_pushes   = 0;
    PipelineFullAttrs attrs;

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

            n_pushes += n_buf + 1;  /* +1 for the EOF push */
            if (try_parse_buffer(buf, n_buf, "STREAM-1", &attrs)) {
                n_accepted++;
                n_buf = 0;
            }
        }
    }

    double t1 = now_us();
    double elapsed_us = t1 - t0;

    double elapsed_ms  = elapsed_us / 1000.0;
    double ev_per_sec  = (double)total_events / elapsed_us * 1e6;
    double per_event_us  = elapsed_us / (double)total_events;
    double per_push_us   = elapsed_us / (double)n_pushes;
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
    printf("  Total pushes (work)   : %10lld\n",    n_pushes);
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

    printf("BENCH_SUMMARY mode=stream_baseline grammar=pipeline_full phrases=%d "
           "events=%d throughput=%.0f per_event_us=%.3f "
           "per_phrase_us=%.3f reparse_multiplier=%.2f peak_ws_kb=%llu\n",
           N_PHRASES, total_events,
           ev_per_sec, per_event_us, per_phrase_us,
           (double)n_pushes / (double)total_events,
           (unsigned long long)peak_ws_kb);

    return 0;
}
