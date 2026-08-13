/*
 * bench_baseline.c — External baseline benchmark using stock GNU Bison 3.8.2.
 *
 * This driver measures throughput of the order grammar (mon.y) when parsed
 * by an UNMODIFIED Bison-generated push parser. There is no streaming runtime
 * (no stream_monitor.c), no per-subject session map, no speculative-clone
 * mechanism. Each phrase is parsed in batch mode: a fresh monpstate is
 * allocated, every event of the phrase is pushed, an explicit EOF (token 0)
 * is pushed to drive the parser to acceptance, and the per-phrase attribute
 * record (latest_order in MonCtx) is then read.
 *
 * Build:
 *   cl bench_baseline.c generated_stock/mon.tab.c
 *
 * The parser must be generated with /usr/bin/bison (stock 3.8.2), NOT with
 * the custom 3.8.2.64-8034-modified build. The two parsers compile from the
 * same grammar file but differ in the skeleton: the stock skeleton lacks
 * yypstate_clone, yy_check_valid_prefix, and yypstate_set_prefix_callback.
 *
 * The numbers from this driver, compared against the streaming bench_order.exe
 * numbers, answer the methodological question raised in Thesis Chapter 11:
 * how does the streaming variant's throughput compare against a true external
 * batch-Bison baseline running on the same workload and hardware?
 *
 * Methodology mirrors bench.c:
 *   - 20 warm-up waves (not measured) + 200 measured waves
 *   - 100 subjects per wave, 5 events per phrase = 500 events/wave
 *   - Total measured events = 200 * 100 * 5 = 100,000
 *   - QueryPerformanceCounter timing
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
#define SUBJECTS_PER_WAVE  100
#define N_WARMUP_WAVES      20
#define N_MEASURED_WAVES   200
#define N_EVENTS_PER_PHRASE 5

/* ── High-resolution timer ──────────────────────────────────────────── */
static double g_qpc_us;

static inline double now_us(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / g_qpc_us;
}

/* monerror is provided by mon.y's %code block, compiled into mon.tab.c.
   We do not define it here. The MonCtx::suppress_output flag (set below)
   prevents error messages from leaking onto stderr during warm-up. */

/* ── One phrase parsed in pure batch mode ───────────────────────────── */
/*
 * Allocates a fresh parser, pushes the 5 events of the happy-path order
 * phrase, then pushes EOF to drive acceptance. Reads the per-phrase
 * attributes from ctx.latest_order. Mirrors the work done by stock Bison
 * in batch mode (yyparse called once over a complete phrase), expressed
 * through the push API for parity with the streaming variant's call path.
 *
 * If push_us_accum is non-NULL, every push call is individually QPC-bracketed
 * and the elapsed time is added to *push_us_accum and *push_count_accum is
 * incremented. This mirrors the per-push timing performed by bench.c so the
 * two measurements are directly comparable.
 *
 * Returns 1 if the phrase was accepted and attributes populated, 0 otherwise.
 */
static int parse_phrase_batch(const int *tokens, int n_tokens,
                              const char *subject_id, int64_t base_ts,
                              double *push_us_accum, int *push_count_accum,
                              OrderAttrs *out)
{
    monpstate *ps = monpstate_new();
    if (!ps) return 0;

    MonCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.suppress_output = 1;

    int rc = 0;
    for (int j = 0; j < n_tokens; j++) {
        MONSTYPE val;
        memset(&val, 0, sizeof(val));
        strncpy(val.event.order_id, subject_id, sizeof(val.event.order_id) - 1);
        val.event.ts = base_ts + (int64_t)j * 1000LL;

        MONLTYPE loc;
        memset(&loc, 0, sizeof(loc));

        double t0 = push_us_accum ? now_us() : 0.0;
        rc = monpush_parse(ps, tokens[j], &val, &loc, &ctx);
        if (push_us_accum) {
            *push_us_accum += (now_us() - t0);
            (*push_count_accum)++;
        }
        if (rc != YYPUSH_MORE) goto done;
    }

    /* End-of-phrase EOF push: drives the parser to acceptance. */
    {
        MONSTYPE val;
        memset(&val, 0, sizeof(val));
        MONLTYPE loc;
        memset(&loc, 0, sizeof(loc));
        double t0 = push_us_accum ? now_us() : 0.0;
        rc = monpush_parse(ps, 0, &val, &loc, &ctx);
        if (push_us_accum) {
            *push_us_accum += (now_us() - t0);
            (*push_count_accum)++;
        }
    }

done:
    if (out) *out = ctx.latest_order;
    monpstate_delete(ps);
    return (rc == 0) ? 1 : 0;
}

/* ── Wave runner ────────────────────────────────────────────────────── */

typedef struct WaveResult {
    double wall_us;          /* total wall-clock for the wave         */
    double push_us;          /* sum of per-push QPC-bracketed times   */
    int    push_count;       /* number of pushes measured             */
    int    snapshots;
    int    total_events;
} WaveResult;

static void run_wave(const int *tokens, int n_tokens, int wave_idx,
                     int measure, WaveResult *out)
{
    char sid[40];
    double t0 = measure ? now_us() : 0.0;

    for (int s = 0; s < SUBJECTS_PER_WAVE; s++) {
        snprintf(sid, sizeof(sid), "W%04dS%03d", wave_idx, s);
        OrderAttrs attrs;
        double *pa = measure ? &out->push_us    : NULL;
        int    *pc = measure ? &out->push_count : NULL;
        int ok = parse_phrase_batch(tokens, n_tokens, sid,
                                    (int64_t)s * 100000LL,
                                    pa, pc, &attrs);
        if (measure) {
            out->snapshots    += ok;
            out->total_events += n_tokens;
        }
    }

    if (measure) {
        double t1 = now_us();
        out->wall_us = t1 - t0;
    }
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main(void) {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpc_us = (double)freq.QuadPart / 1000000.0;

    /* Happy-path token sequence for the order grammar. */
    const int tokens[N_EVENTS_PER_PHRASE] = {
        ORDER_CREATED,
        PAYMENT_AUTHORIZED,
        INVENTORY_RESERVED,
        SHIPMENT_CREATED,
        ORDER_COMPLETED
    };

    const int total_subjects = N_MEASURED_WAVES * SUBJECTS_PER_WAVE;
    const int total_events   = total_subjects * N_EVENTS_PER_PHRASE;

    printf("================================================\n");
    printf("  External baseline: STOCK GNU Bison 3.8.2      \n");
    printf("================================================\n");
    printf("  Grammar         : order (batch per phrase)\n");
    printf("  Events/phrase   : %d\n", N_EVENTS_PER_PHRASE);
    printf("  Subjects        : %d  (%d waves x %d)\n",
           total_subjects, N_MEASURED_WAVES, SUBJECTS_PER_WAVE);
    printf("  Total events    : %d\n", total_events);
    printf("  Parser model    : fresh monpstate per phrase, explicit EOF\n");
    printf("  No streaming runtime, no session map, no clone hook\n\n");

    printf("Warming up (%d waves, not measured)...\n", N_WARMUP_WAVES);
    for (int w = 0; w < N_WARMUP_WAVES; w++)
        run_wave(tokens, N_EVENTS_PER_PHRASE, w, 0, NULL);

    printf("Measuring  (%d waves)...\n\n", N_MEASURED_WAVES);

    WaveResult totals = {0};
    double total_wall_us = 0.0;

    for (int w = 0; w < N_MEASURED_WAVES; w++) {
        WaveResult wr = {0};
        run_wave(tokens, N_EVENTS_PER_PHRASE, N_WARMUP_WAVES + w, 1, &wr);
        total_wall_us     += wr.wall_us;
        totals.snapshots  += wr.snapshots;
        totals.push_us    += wr.push_us;
        totals.push_count += wr.push_count;
    }

    double elapsed_ms      = total_wall_us / 1000.0;
    double events_per_sec  = (double)total_events / total_wall_us * 1e6;
    double phrases_per_sec = (double)totals.snapshots / total_wall_us * 1e6;
    double avg_phrase_us   = total_wall_us / (double)totals.snapshots;
    double avg_push_us     = total_wall_us / (double)total_events;
    /* Per-push QPC-bracketed average (directly comparable to bench.c's
       avg_push_us, since both bracket every push with QPC). */
    double avg_qpc_push_us = (totals.push_count > 0)
                              ? totals.push_us / totals.push_count : 0.0;

    /* Peak working-set memory after the full benchmark run. */
    PROCESS_MEMORY_COUNTERS pmc;
    SIZE_T peak_ws_kb = 0;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        peak_ws_kb = pmc.PeakWorkingSetSize / 1024;
    }

    printf("========== Baseline Results ==========\n");
    printf("  Total elapsed        : %8.2f ms\n",       elapsed_ms);
    printf("  Total events parsed  : %8d\n",            total_events);
    printf("  Phrases accepted     : %8d / %d\n",       totals.snapshots, total_subjects);
    printf("\n");
    printf("  Throughput           : %10.0f events/sec\n",   events_per_sec);
    printf("  Phrase rate          : %10.0f phrases/sec\n",  phrases_per_sec);
    printf("\n");
    printf("  Avg per-phrase cost  : %8.3f us/phrase\n",    avg_phrase_us);
    printf("  Avg per-event cost   : %8.3f us/event (wall-clock)\n", avg_push_us);
    printf("  Avg per-push QPC     : %8.3f us/push  (per-push bracketed)\n",
           avg_qpc_push_us);
    printf("  Peak working set     : %8llu KB\n",
           (unsigned long long)peak_ws_kb);
    printf("======================================\n\n");

    printf("BENCH_SUMMARY mode=baseline grammar=order events_per_phrase=%d "
           "throughput=%.0f phrases_per_sec=%.0f "
           "avg_event_us=%.3f avg_qpc_push_us=%.3f avg_phrase_us=%.3f "
           "peak_ws_kb=%llu\n",
           N_EVENTS_PER_PHRASE,
           events_per_sec, phrases_per_sec,
           avg_push_us, avg_qpc_push_us, avg_phrase_us,
           (unsigned long long)peak_ws_kb);

    return 0;
}
