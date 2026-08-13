/*
 * pipeline_plugin.c — Grammar-specific plugin for the CI/CD pipeline monitor.
 *
 * Implements the stream_grammar_* interface declared in stream_grammar.h
 * for the pipeline.y grammar (api.prefix {pip}).
 *
 * Token set:
 *   BUILD_STARTED, BUILD_PASSED, BUILD_FAILED,
 *   TESTS_PASSED, TESTS_FAILED,
 *   DEPLOY_STARTED, DEPLOY_SUCCESS, DEPLOY_FAILED
 *
 * To swap this grammar into the streaming runtime, replace mon_plugin.c
 * with this file in the build.  stream_monitor.c is untouched.
 */

#include "../include/stream_grammar.h"
#include "../generated/pipeline.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Token lookup ───────────────────────────────────────────────────── */

static int event_name_to_token(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "BUILD_STARTED")   == 0) return BUILD_STARTED;
    if (strcmp(name, "BUILD_PASSED")    == 0) return BUILD_PASSED;
    if (strcmp(name, "BUILD_FAILED")    == 0) return BUILD_FAILED;
    if (strcmp(name, "TESTS_PASSED")    == 0) return TESTS_PASSED;
    if (strcmp(name, "TESTS_FAILED")    == 0) return TESTS_FAILED;
    if (strcmp(name, "DEPLOY_STARTED")  == 0) return DEPLOY_STARTED;
    if (strcmp(name, "DEPLOY_SUCCESS")  == 0) return DEPLOY_SUCCESS;
    if (strcmp(name, "DEPLOY_FAILED")   == 0) return DEPLOY_FAILED;
    return -1;
}

/* ── Aggregate helpers ──────────────────────────────────────────────── */

static void merge_pipeline_into_stats(PipelineStats *s, const PipelineAttrs *p) {
    s->total_pipelines++;
    if (p->deployed)      s->deployed++;
    if (p->build_failed)  s->build_failures++;
    if (p->tests_failed)  s->test_failures++;
    if (p->deploy_failed) s->deploy_failures++;
    s->total_duration_ms += (long long)(p->duration_seconds * 1000.0);
    if (p->sla_breached)  s->sla_breaches++;
    strncpy(s->last_pipeline_id,     p->pipeline_id,   sizeof(s->last_pipeline_id) - 1);
    strncpy(s->last_status,          p->final_status,  sizeof(s->last_status)      - 1);
    s->last_duration_seconds = p->duration_seconds;
    s->last_sla_breached     = p->sla_breached;
}

/* ── Thread-local speculative-prefix flag ───────────────────────────── */

static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(pippstate      *ps,
                            pippstate      *completed,
                            PIPSTYPE const *result)
{
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}

/* ── stream_grammar_* implementation ────────────────────────────────── */

void *stream_grammar_new_parser(void) {
    return pippstate_new();
}

void stream_grammar_delete_parser(void *ps) {
    if (ps) pippstate_delete((pippstate *)ps);
}

void *stream_grammar_create_ctx(void) {
    return calloc(1, sizeof(PipCtx));
}

void stream_grammar_destroy_ctx(void *ctx) {
    free(ctx);
}

void *stream_grammar_create_aggregate(void) {
    return calloc(1, sizeof(PipelineStats));
}

void stream_grammar_destroy_aggregate(void *agg) {
    free(agg);
}

int stream_grammar_push_event(void       *ps,
                               const char *event_name,
                               const char *subject_id,
                               int64_t     timestamp_ms,
                               void       *ctx)
{
    int token = event_name_to_token(event_name);
    if (token < 0) return STREAM_PUSH_REJECT;

    PIPSTYPE val;
    memset(&val, 0, sizeof(val));
    strncpy(val.event.pipeline_id, subject_id, sizeof(val.event.pipeline_id) - 1);
    val.event.ts = (long long)timestamp_ms;

    PIPLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    PipCtx *pctx = (PipCtx *)ctx;
    pippstate_set_prefix_callback((pippstate *)ps, on_valid_prefix);

    g_snapshot_updated    = 0;
    pctx->suppress_output = 1;

    int rc = pippush_parse((pippstate *)ps, token, &val, &loc, ctx);

    pctx->suppress_output = 0;

    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}

void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_pipeline_into_stats((PipelineStats *)agg,
                              &((PipCtx *)ctx)->latest_pipeline);
}

int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz) {
    const PipelineStats *s = (const PipelineStats *)agg;
    if (!s || !buf || buf_sz <= 0) return 0;

    int n = snprintf(buf, (size_t)buf_sz,
        "{"
        "\"totalPipelines\":%d,"
        "\"deployed\":%d,"
        "\"buildFailures\":%d,"
        "\"testFailures\":%d,"
        "\"deployFailures\":%d,"
        "\"slaBreaches\":%d,"
        "\"totalDurationMs\":%lld,"
        "\"lastPipelineId\":\"%s\","
        "\"lastStatus\":\"%s\","
        "\"lastDurationSeconds\":%.3f,"
        "\"lastSlaBreached\":%s"
        "}",
        s->total_pipelines,
        s->deployed,
        s->build_failures,
        s->test_failures,
        s->deploy_failures,
        s->sla_breaches,
        s->total_duration_ms,
        s->last_pipeline_id,
        s->last_status,
        s->last_duration_seconds,
        s->last_sla_breached ? "true" : "false"
    );

    return (n > 0 && n < buf_sz) ? n : 0;
}

/* ── Benchmark helpers ──────────────────────────────────────────────── */

const char *stream_grammar_name(void) {
    return "pipeline";
}

const char **stream_grammar_bench_events(void) {
    static const char *events[] = {
        "BUILD_STARTED",
        "BUILD_PASSED",
        "TESTS_PASSED",
        "DEPLOY_STARTED",
        "DEPLOY_SUCCESS",
        NULL
    };
    return events;
}
