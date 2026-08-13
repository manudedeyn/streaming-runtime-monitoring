/*
 * pipeline_full_plugin.c — Grammar plugin for the extended (21-event)
 * CI/CD pipeline grammar.
 *
 * This mirrors pipeline_plugin.c exactly, but with the longer happy-path
 * sequence supplied by pipeline_full.y. It exists so the streaming variant
 * and the stock-Bison baselines can be benchmarked on the long-phrase
 * workload that the extended pipeline case study studies.
 */

#include "../include/stream_grammar.h"
#include "../generated/pipeline_full.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Token lookup ───────────────────────────────────────────────────── */

static int event_name_to_token(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "BUILD_STARTED")               == 0) return BUILD_STARTED;
    if (strcmp(name, "CHECKOUT_STARTED")            == 0) return CHECKOUT_STARTED;
    if (strcmp(name, "CHECKOUT_COMPLETED")          == 0) return CHECKOUT_COMPLETED;
    if (strcmp(name, "DEPS_INSTALL_STARTED")        == 0) return DEPS_INSTALL_STARTED;
    if (strcmp(name, "DEPS_INSTALL_COMPLETED")      == 0) return DEPS_INSTALL_COMPLETED;
    if (strcmp(name, "COMPILE_STARTED")             == 0) return COMPILE_STARTED;
    if (strcmp(name, "COMPILE_COMPLETED")           == 0) return COMPILE_COMPLETED;
    if (strcmp(name, "COMPILE_FAILED")              == 0) return COMPILE_FAILED;
    if (strcmp(name, "UNIT_TESTS_STARTED")          == 0) return UNIT_TESTS_STARTED;
    if (strcmp(name, "UNIT_TESTS_COMPLETED")        == 0) return UNIT_TESTS_COMPLETED;
    if (strcmp(name, "INTEGRATION_TESTS_STARTED")   == 0) return INTEGRATION_TESTS_STARTED;
    if (strcmp(name, "INTEGRATION_TESTS_COMPLETED") == 0) return INTEGRATION_TESTS_COMPLETED;
    if (strcmp(name, "LINT_STARTED")                == 0) return LINT_STARTED;
    if (strcmp(name, "LINT_COMPLETED")              == 0) return LINT_COMPLETED;
    if (strcmp(name, "SECURITY_SCAN_STARTED")       == 0) return SECURITY_SCAN_STARTED;
    if (strcmp(name, "SECURITY_SCAN_COMPLETED")     == 0) return SECURITY_SCAN_COMPLETED;
    if (strcmp(name, "ARTIFACT_BUILD_STARTED")      == 0) return ARTIFACT_BUILD_STARTED;
    if (strcmp(name, "ARTIFACT_BUILD_COMPLETED")    == 0) return ARTIFACT_BUILD_COMPLETED;
    if (strcmp(name, "DEPLOY_STARTED")              == 0) return DEPLOY_STARTED;
    if (strcmp(name, "DEPLOY_COMPLETED")            == 0) return DEPLOY_COMPLETED;
    if (strcmp(name, "DEPLOY_FAILED")               == 0) return DEPLOY_FAILED;
    if (strcmp(name, "SMOKE_TEST_STARTED")          == 0) return SMOKE_TEST_STARTED;
    if (strcmp(name, "SMOKE_TEST_COMPLETED")        == 0) return SMOKE_TEST_COMPLETED;
    return -1;
}

/* ── Aggregate helpers ──────────────────────────────────────────────── */

static void merge_pipeline_into_stats(PipelineFullStats *s,
                                       const PipelineFullAttrs *p) {
    s->total_pipelines++;
    if      (strcmp(p->final_status, "DEPLOYED")       == 0) s->deployed++;
    else if (strcmp(p->final_status, "COMPILE_FAILED") == 0) s->compile_failures++;
    else if (strcmp(p->final_status, "DEPLOY_FAILED")  == 0) s->deploy_failures++;
    s->total_duration_ms += (long long)(p->duration_seconds * 1000.0);
    if (p->sla_breached)  s->sla_breaches++;
    strncpy(s->last_pipeline_id,     p->pipeline_id,   sizeof(s->last_pipeline_id) - 1);
    strncpy(s->last_status,          p->final_status,  sizeof(s->last_status)      - 1);
    s->last_duration_seconds = p->duration_seconds;
    s->last_sla_breached     = p->sla_breached;
}

/* ── Thread-local speculative-prefix flag ───────────────────────────── */

static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(pipfpstate       *ps,
                            pipfpstate       *completed,
                            PIPFSTYPE const  *result)
{
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}

/* ── stream_grammar_* implementation ────────────────────────────────── */

void *stream_grammar_new_parser(void) {
    return pipfpstate_new();
}

void stream_grammar_delete_parser(void *ps) {
    if (ps) pipfpstate_delete((pipfpstate *)ps);
}

void *stream_grammar_create_ctx(void) {
    return calloc(1, sizeof(PipFullCtx));
}

void stream_grammar_destroy_ctx(void *ctx) {
    free(ctx);
}

void *stream_grammar_create_aggregate(void) {
    return calloc(1, sizeof(PipelineFullStats));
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

    PIPFSTYPE val;
    memset(&val, 0, sizeof(val));
    strncpy(val.event.pipeline_id, subject_id, sizeof(val.event.pipeline_id) - 1);
    val.event.ts = (long long)timestamp_ms;

    PIPFLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    PipFullCtx *pctx = (PipFullCtx *)ctx;
    pipfpstate_set_prefix_callback((pipfpstate *)ps, on_valid_prefix);

    g_snapshot_updated    = 0;
    pctx->suppress_output = 1;

    int rc = pipfpush_parse((pipfpstate *)ps, token, &val, &loc, ctx);

    pctx->suppress_output = 0;

    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}

void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_pipeline_into_stats((PipelineFullStats *)agg,
                              &((PipFullCtx *)ctx)->latest_pipeline);
}

int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz) {
    const PipelineFullStats *s = (const PipelineFullStats *)agg;
    if (!s || !buf || buf_sz <= 0) return 0;

    int n = snprintf(buf, (size_t)buf_sz,
        "{"
        "\"totalPipelines\":%d,"
        "\"deployed\":%d,"
        "\"compileFailures\":%d,"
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
        s->compile_failures,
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
    return "pipeline_full";
}

const char **stream_grammar_bench_events(void) {
    static const char *events[] = {
        "BUILD_STARTED",
        "CHECKOUT_STARTED",            "CHECKOUT_COMPLETED",
        "DEPS_INSTALL_STARTED",        "DEPS_INSTALL_COMPLETED",
        "COMPILE_STARTED",             "COMPILE_COMPLETED",
        "UNIT_TESTS_STARTED",          "UNIT_TESTS_COMPLETED",
        "INTEGRATION_TESTS_STARTED",   "INTEGRATION_TESTS_COMPLETED",
        "LINT_STARTED",                "LINT_COMPLETED",
        "SECURITY_SCAN_STARTED",       "SECURITY_SCAN_COMPLETED",
        "ARTIFACT_BUILD_STARTED",      "ARTIFACT_BUILD_COMPLETED",
        "DEPLOY_STARTED",              "DEPLOY_COMPLETED",
        "SMOKE_TEST_STARTED",          "SMOKE_TEST_COMPLETED",
        NULL
    };
    return events;
}
