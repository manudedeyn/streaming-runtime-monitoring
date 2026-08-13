/*
 * trace_plugin.c — Grammar plugin for the distributed-trace monitor.
 *
 * Implements the same stream_grammar_* interface (stream_grammar.h) that
 * mon_plugin.c implements for the order grammar — demonstrating that the
 * grammar-agnostic runtime (stream_monitor.c) and the two-level ABI run the
 * long-phrase distributed-trace grammar with NO changes to the runtime, the
 * external ABI, or the Azure host: only this plugin file differs.
 *
 * Token set (trace.y, api.prefix {tr}):
 *   TRACE_START, SPAN_OK, SPAN_ERROR, TRACE_END
 *
 * One subject = one trace; one phrase = TRACE_START (SPAN)* TRACE_END.
 */

#include "../include/stream_grammar.h"
#include "../generated/trace.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Session-wide aggregate (plugin-private; runtime sees it as void*) ── */
typedef struct TraceStats {
    int       total_traces;
    long      total_spans;
    long      total_errors;     /* errored child spans                     */
    int       error_traces;     /* traces with >= 1 errored span           */
    int       sla_breaches;
    long long total_duration_ms;
    char      last_trace_id[64];
    int       last_spans;
    int       last_errors;
    double    last_duration_seconds;
    int       last_sla_breached;
} TraceStats;

/* ── Token lookup ───────────────────────────────────────────────────── */
static int event_name_to_token(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "TRACE_START") == 0) return TRACE_START;
    if (strcmp(name, "SPAN_OK")     == 0) return SPAN_OK;
    if (strcmp(name, "SPAN_ERROR")  == 0) return SPAN_ERROR;
    if (strcmp(name, "TRACE_END")   == 0) return TRACE_END;
    return -1;
}

/* ── Aggregate helper ───────────────────────────────────────────────── */
static void merge_trace_into_stats(TraceStats *s, const TrAttrs *t) {
    s->total_traces++;
    s->total_spans  += t->n_spans;
    s->total_errors += t->n_errors;
    if (t->n_errors > 0)  s->error_traces++;
    if (t->sla_breached)  s->sla_breaches++;
    s->total_duration_ms += (long long)t->duration_ms;
    strncpy(s->last_trace_id, t->trace_id, sizeof(s->last_trace_id) - 1);
    s->last_spans            = t->n_spans;
    s->last_errors           = t->n_errors;
    s->last_duration_seconds = t->duration_ms / 1000.0;
    s->last_sla_breached     = t->sla_breached;
}

/* ── Thread-local speculative-prefix flag (see mon_plugin.c rationale) ── */
static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(trpstate *ps, trpstate *completed, TRSTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}

/* ── Parser-instance lifecycle ──────────────────────────────────────── */
void *stream_grammar_new_parser(void)      { return trpstate_new(); }
void  stream_grammar_delete_parser(void *ps) { if (ps) trpstate_delete((trpstate *)ps); }

/* ── Per-subject context lifecycle ──────────────────────────────────── */
void *stream_grammar_create_ctx(void)      { return calloc(1, sizeof(TrCtx)); }
void  stream_grammar_destroy_ctx(void *ctx) { free(ctx); }

/* ── Aggregate lifecycle ─────────────────────────────────────────────── */
void *stream_grammar_create_aggregate(void)      { return calloc(1, sizeof(TraceStats)); }
void  stream_grammar_destroy_aggregate(void *agg) { free(agg); }

/* ── Event processing ────────────────────────────────────────────────── */
int stream_grammar_push_event(void       *ps,
                              const char *event_name,
                              const char *subject_id,
                              int64_t     timestamp_ms,
                              void       *ctx)
{
    int token = event_name_to_token(event_name);
    if (token < 0) return STREAM_PUSH_REJECT;

    TRSTYPE val;
    memset(&val, 0, sizeof(val));
    val.event.ts         = (long long)timestamp_ms;
    val.event.is_error   = (token == SPAN_ERROR) ? 1 : 0;
    val.event.latency_ms = 0;

    TRLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    TrCtx *tctx = (TrCtx *)ctx;
    trpstate_set_prefix_callback((trpstate *)ps, on_valid_prefix);

    g_snapshot_updated    = 0;
    tctx->suppress_output = 1;

    int rc = trpush_parse((trpstate *)ps, token, &val, &loc, ctx);

    tctx->suppress_output = 0;

    if (rc == 1) return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) {
        /* The grammar carries no trace id on its tokens; stamp the subject
           id into the completed attributes for aggregation/reporting. */
        strncpy(tctx->latest.trace_id, subject_id ? subject_id : "",
                sizeof(tctx->latest.trace_id) - 1);
        return STREAM_PUSH_SNAPSHOT;
    }
    return STREAM_PUSH_MORE;
}

/* ── Result aggregation ──────────────────────────────────────────────── */
void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_trace_into_stats((TraceStats *)agg, &((TrCtx *)ctx)->latest);
}

/* ── Snapshot serialisation ──────────────────────────────────────────── */
int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz) {
    const TraceStats *s = (const TraceStats *)agg;
    if (!s || !buf || buf_sz <= 0) return 0;

    int n = snprintf(buf, (size_t)buf_sz,
        "{"
        "\"totalTraces\":%d,"
        "\"totalSpans\":%ld,"
        "\"totalErroredSpans\":%ld,"
        "\"errorTraces\":%d,"
        "\"slaBreaches\":%d,"
        "\"totalDurationMs\":%lld,"
        "\"lastTraceId\":\"%s\","
        "\"lastSpans\":%d,"
        "\"lastErrors\":%d,"
        "\"lastDurationSeconds\":%.3f,"
        "\"lastSlaBreached\":%s"
        "}",
        s->total_traces,
        s->total_spans,
        s->total_errors,
        s->error_traces,
        s->sla_breaches,
        s->total_duration_ms,
        s->last_trace_id,
        s->last_spans,
        s->last_errors,
        s->last_duration_seconds,
        s->last_sla_breached ? "true" : "false"
    );
    return (n > 0 && n < buf_sz) ? n : 0;
}

/* ── Benchmark helpers ──────────────────────────────────────────────── */
const char *stream_grammar_name(void) { return "trace"; }

const char **stream_grammar_bench_events(void) {
    static const char *events[] = {
        "TRACE_START", "SPAN_OK", "SPAN_OK", "SPAN_ERROR", "TRACE_END", NULL
    };
    return events;
}
