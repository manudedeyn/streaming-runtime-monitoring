/*
 * bench_pipeline_full_baseline.c — Stock GNU Bison 3.8.2 baseline on the
 * extended (21-event) pipeline grammar, pre-segmented batch mode.
 *
 * Mirrors bench_baseline.c but targets pipeline_full.y. Each phrase is
 * parsed with a fresh stock pipfpstate, the 21 happy-path events are
 * pushed in order, then explicit EOF (token 0) is pushed to drive
 * acceptance. This is the friendliest possible workload for stock Bison:
 * phrase boundaries are given for free, so there is no re-parsing.
 *
 * Build:
 *   cl bench_pipeline_full_baseline.c generated_stock/pipeline_full.tab.c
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
#define SUBJECTS_PER_WAVE   100
#define N_WARMUP_WAVES       20
#define N_MEASURED_WAVES    200
#define N_EVENTS_PER_PHRASE  21

/* ── High-resolution timer ──────────────────────────────────────────── */
static double g_qpc_us;

static inline double now_us(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / g_qpc_us;
}

/* pipferror is provided by pipeline_full.y's %code block. */

static int parse_phrase_batch(const int *tokens, int n_tokens,
                              const char *subject_id, int64_t base_ts,
                              double *push_us_accum, int *push_count_accum,
                              PipelineFullAttrs *out)
{
    pipfpstate *ps = pipfpstate_new();
    if (!ps) return 0;

    PipFullCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.suppress_output = 1;

    int rc = 0;
    for (int j = 0; j < n_tokens; j++) {
        PIPFSTYPE val;
        memset(&val, 0, sizeof(val));
        strncpy(val.event.pipeline_id, subject_id, sizeof(val.event.pipeline_id) - 1);
        val.event.ts = base_ts + (int64_t)j * 1000LL;

        PIPFLTYPE loc;
        memset(&loc, 0, sizeof(loc));

        double t0 = push_us_accum ? now_us() : 0.0;
        rc = pipfpush_parse(ps, tokens[j], &val, &loc, &ctx);
        if (push_us_accum) {
            *push_us_accum += (now_us() - t0);
            (*push_count_accum)++;
        }
        if (rc != YYPUSH_MORE) goto done;
    }

    {
        PIPFSTYPE val;
        memset(&val, 0, sizeof(val));
        PIPFLTYPE loc;
        memset(&loc, 0, sizeof(loc));
        double t0 = push_us_accum ? now_us() : 0.0;
        rc = pipfpush_parse(ps, 0, &val, &loc, &ctx);
        if (push_us_accum) {
            *push_us_accum += (now_us() - t0);
            (*push_count_accum)++;
        }
    }

done:
    if (out) *out = ctx.latest_pipeline;
    pipfpstate_delete(ps);
    return (rc == 0) ? 1 : 0;
}

typedef struct WaveResult {
    double wall_us;
    double push_us;
    int    push_count;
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
        PipelineFullAttrs attrs;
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

int main(void) {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpc_us = (double)freq.QuadPart / 1000000.0;

    const int tokens[N_EVENTS_PER_PHRASE] = {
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

    const int total_subjects = N_MEASURED_WAVES * SUBJECTS_PER_WAVE;
    const int total_events   = total_subjects * N_EVENTS_PER_PHRASE;

    printf("================================================\n");
    printf("  External baseline: STOCK GNU Bison 3.8.2      \n");
    printf("================================================\n");
    printf("  Grammar         : pipeline_full (batch per phrase)\n");
    printf("  Events/phrase   : %d\n", N_EVENTS_PER_PHRASE);
    printf("  Subjects        : %d  (%d waves x %d)\n",
           total_subjects, N_MEASURED_WAVES, SUBJECTS_PER_WAVE);
    printf("  Total events    : %d\n", total_events);
    printf("  Parser model    : fresh pipfpstate per phrase, explicit EOF\n");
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
    double avg_qpc_push_us = (totals.push_count > 0)
                              ? totals.push_us / totals.push_count : 0.0;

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

    printf("BENCH_SUMMARY mode=baseline grammar=pipeline_full events_per_phrase=%d "
           "throughput=%.0f phrases_per_sec=%.0f "
           "avg_event_us=%.3f avg_qpc_push_us=%.3f avg_phrase_us=%.3f "
           "peak_ws_kb=%llu\n",
           N_EVENTS_PER_PHRASE,
           events_per_sec, phrases_per_sec,
           avg_push_us, avg_qpc_push_us, avg_phrase_us,
           (unsigned long long)peak_ws_kb);

    return 0;
}
