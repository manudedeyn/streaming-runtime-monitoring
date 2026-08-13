/*
 * bench.c — Grammar-agnostic performance benchmark for the streaming monitor.
 *
 * Link this file against any one grammar plugin to produce a grammar-specific
 * benchmark executable.  The build produces three variants:
 *
 *   bench_order.exe    = bench.c + stream_monitor.c + mon_plugin.c + mon.tab.c
 *   bench_tx.exe       = bench.c + stream_monitor.c + tx_plugin.c  + tx.tab.c
 *   bench_pipeline.exe = bench.c + stream_monitor.c + pipeline_plugin.c + pipeline.tab.c
 *
 * The grammar plugin supplies:
 *   stream_grammar_name()         — human-readable label printed in results
 *   stream_grammar_bench_events() — null-terminated event-name array (happy path)
 *
 * ── Methodology ─────────────────────────────────────────────────────────────
 *
 * Events are pushed synchronously (no I/O, no threading) so the numbers
 * reflect pure parser throughput.
 *
 * Subjects are processed in waves of SUBJECTS_PER_WAVE through a fresh session
 * per wave.  This avoids filling the 256-slot subject hash map in stream_monitor.c
 * while still exercising realistic session lifecycle overhead.
 *
 * Two timing modes per wave:
 *   - Per-push timing: each call to stream_session_push_named is individually
 *     timed with QueryPerformanceCounter.  This isolates the snapshot-triggering
 *     push (the last event of a phrase) from ordinary mid-phrase pushes.
 *   - Wall-clock timing: the entire wave (excluding session create/destroy) is
 *     timed end-to-end for throughput.
 *
 * ── Metrics reported ────────────────────────────────────────────────────────
 *
 *   Throughput          — total events / elapsed wall-clock time
 *   Snapshot rate       — completed phrases / elapsed time
 *   Avg push latency    — mean time per stream_session_push_named call
 *   Snapshot latency    — mean time for the snapshot-triggering push only;
 *                         this is the KEY thesis metric — it captures the cost
 *                         of cloning the parser state and speculatively pushing
 *                         EOF (yypstate_clone + yypush_parse with YYEOF)
 *
 * ── Interpretation (for thesis) ─────────────────────────────────────────────
 *
 * The snapshot latency is the overhead added by incremental attribute grammar
 * evaluation over a non-speculative push parser.  A low ratio
 * (snapshot_latency / avg_push_latency) demonstrates that the speculative clone
 * is cheap relative to a normal shift.
 */

#include "../include/stream_monitor_api.h"
#include "../include/stream_grammar.h"

#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#pragma comment(lib, "psapi.lib")

/* ── Benchmark parameters ───────────────────────────────────────────── */
#define SUBJECTS_PER_WAVE  100   /* well under SUBJECT_MAP_SIZE=256       */
#define N_WARMUP_WAVES      20   /* waves excluded from measurement        */
#define N_MEASURED_WAVES   200   /* waves included in measurement          */
/* Total measured subjects = N_MEASURED_WAVES * SUBJECTS_PER_WAVE = 20 000 */

/* ── High-resolution timer ──────────────────────────────────────────── */
static double g_qpc_us;   /* QPC ticks per microsecond */

static inline double now_us(void) {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / g_qpc_us;
}

/* ── Wave runner ────────────────────────────────────────────────────── */

typedef struct WaveResult {
    double wall_us;        /* total elapsed µs for all push calls in wave  */
    double snapshot_us;    /* sum of snapshot-triggering push durations     */
    int    snapshots;      /* number of phrases completed                   */
    int    total_pushes;   /* total push calls                              */
} WaveResult;

static void run_wave(const char **events, int n_events, int wave_idx,
                     int measure, WaveResult *out)
{
    void *session = stream_session_create();
    char sid[40];

    double t_wall_start = measure ? now_us() : 0.0;

    for (int s = 0; s < SUBJECTS_PER_WAVE; s++) {
        /* Unique subject id: avoids hash collisions across waves */
        snprintf(sid, sizeof(sid), "W%04dS%03d", wave_idx, s);

        for (int j = 0; j < n_events; j++) {
            double t0 = measure ? now_us() : 0.0;

            int rc = stream_session_push_named(
                session, events[j], sid,
                (int64_t)(j * 1000LL + (long long)s * 100000LL));

            if (measure) {
                double t1 = now_us();
                out->total_pushes++;
                if (rc == STREAM_PUSH_SNAPSHOT) {
                    out->snapshot_us += (t1 - t0);
                    out->snapshots++;
                }
            }
        }
    }

    if (measure) {
        double t_wall_end = now_us();
        out->wall_us = t_wall_end - t_wall_start;
    }

    stream_session_destroy(session);
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main(void) {
    /* Initialise QPC */
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpc_us = (double)freq.QuadPart / 1000000.0;

    /* Get grammar info from plugin */
    const char  *grammar_name = stream_grammar_name();
    const char **events       = stream_grammar_bench_events();
    int          n_events     = 0;
    while (events[n_events]) n_events++;

    const int total_subjects = N_MEASURED_WAVES * SUBJECTS_PER_WAVE;
    const int total_events   = total_subjects * n_events;

    printf("========================================\n");
    printf("  Streaming monitor — grammar benchmark \n");
    printf("========================================\n");
    printf("  Grammar         : %s\n",   grammar_name);
    printf("  Events/phrase   : %d\n",   n_events);
    printf("  Happy-path seq  :");
    for (int i = 0; i < n_events; i++) printf(" %s", events[i]);
    printf("\n");
    printf("  Subjects        : %d  (%d waves x %d)\n",
           total_subjects, N_MEASURED_WAVES, SUBJECTS_PER_WAVE);
    printf("  Total events    : %d\n\n", total_events);

    /* ── Warm-up ────────────────────────────────────────────────────── */
    printf("Warming up (%d waves, not measured)...\n", N_WARMUP_WAVES);
    for (int w = 0; w < N_WARMUP_WAVES; w++)
        run_wave(events, n_events, w, 0, NULL);

    /* ── Measured pass ──────────────────────────────────────────────── */
    printf("Measuring  (%d waves)...\n\n", N_MEASURED_WAVES);

    WaveResult totals = {0};
    double total_wall_us = 0.0;

    for (int w = 0; w < N_MEASURED_WAVES; w++) {
        WaveResult wr = {0};
        run_wave(events, n_events, N_WARMUP_WAVES + w, 1, &wr);
        total_wall_us      += wr.wall_us;
        totals.snapshot_us += wr.snapshot_us;
        totals.snapshots   += wr.snapshots;
        totals.total_pushes+= wr.total_pushes;
    }

    /* ── Compute derived metrics ────────────────────────────────────── */
    double elapsed_ms        = total_wall_us / 1000.0;
    double events_per_sec    = (double)total_events  / total_wall_us * 1e6;
    double snapshots_per_sec = (double)totals.snapshots / total_wall_us * 1e6;

    /* Average push latency (all pushes, including snapshot-triggering ones) */
    double avg_push_us = (totals.total_pushes > 0)
                         ? total_wall_us / totals.total_pushes : 0.0;

    /* Average snapshot-triggering push latency (the speculative-clone cost) */
    double avg_snapshot_us = (totals.snapshots > 0)
                             ? totals.snapshot_us / totals.snapshots : 0.0;

    /* Overhead ratio: how much more expensive is a snapshot push vs a normal push */
    double overhead_ratio = (avg_push_us > 0.0)
                            ? avg_snapshot_us / avg_push_us : 0.0;

    /* ── Memory measurements ────────────────────────────────────────── */
    /*
     * Peak working set captures the maximum resident memory used by the
     * benchmark process across the entire run (warm-up + measured waves).
     * It is reported alongside throughput so the thesis can state a
     * concrete number for the memory footprint claim. Memory per measured
     * subject is the peak working set divided by the total number of
     * subjects, giving an upper bound on per-subject overhead (an upper
     * bound rather than a tight measurement because the working set
     * includes the process's static footprint, the parser tables, and the
     * runtime). For phrase-bounded sessions the per-subject overhead is
     * released when each wave's session is destroyed, so the peak figure
     * captures the maximum concurrent footprint, not the sum over time.
     */
    PROCESS_MEMORY_COUNTERS pmc;
    SIZE_T peak_ws_kb = 0;
    SIZE_T cur_ws_kb  = 0;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        peak_ws_kb = pmc.PeakWorkingSetSize / 1024;
        cur_ws_kb  = pmc.WorkingSetSize     / 1024;
    }
    double bytes_per_subject = (double)(peak_ws_kb * 1024) /
                               (double)SUBJECTS_PER_WAVE;

    /* ── Print results ──────────────────────────────────────────────── */
    printf("========== Results: %-10s ==========\n", grammar_name);
    printf("  Total elapsed        : %8.2f ms\n",    elapsed_ms);
    printf("  Total events pushed  : %8d\n",         total_events);
    printf("  Snapshots detected   : %8d / %d\n",    totals.snapshots, total_subjects);
    printf("\n");
    printf("  Throughput           : %10.0f events/sec\n",    events_per_sec);
    printf("  Snapshot rate        : %10.0f phrases/sec\n",   snapshots_per_sec);
    printf("\n");
    printf("  Avg push latency     : %8.3f us/push\n",        avg_push_us);
    printf("  Snapshot push latency: %8.3f us/push  <-- speculative clone cost\n",
           avg_snapshot_us);
    printf("  Overhead ratio       : %8.2fx  (snapshot vs normal push)\n",
           overhead_ratio);
    printf("\n");
    printf("  Peak working set     : %8llu KB\n", (unsigned long long)peak_ws_kb);
    printf("  Current working set  : %8llu KB\n", (unsigned long long)cur_ws_kb);
    printf("  Bytes / concurrent subject (upper bound): %8.0f\n", bytes_per_subject);
    printf("========================================\n\n");

    /* Machine-readable summary line for run_bench.ps1 to parse */
    printf("BENCH_SUMMARY grammar=%s events_per_phrase=%d "
           "throughput=%.0f snapshot_rate=%.0f "
           "avg_push_us=%.3f snapshot_push_us=%.3f overhead_ratio=%.2f "
           "peak_ws_kb=%llu bytes_per_subject=%.0f\n",
           grammar_name, n_events,
           events_per_sec, snapshots_per_sec,
           avg_push_us, avg_snapshot_us, overhead_ratio,
           (unsigned long long)peak_ws_kb, bytes_per_subject);

    return 0;
}
