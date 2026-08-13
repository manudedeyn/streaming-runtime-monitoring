/*
 * tx_plugin.c — Grammar-specific plugin for the payment transaction monitor.
 *
 * Implements the stream_grammar_* interface declared in stream_grammar.h
 * for the tx.y grammar (api.prefix {tx}).
 *
 * Token set:
 *   TX_INITIATED, TX_AUTHORIZED, TX_SETTLED, TX_DECLINED, TX_REVERSED
 *
 * To swap this grammar into the streaming runtime, replace mon_plugin.c
 * with this file in the build.  stream_monitor.c is untouched.
 */

#include "../include/stream_grammar.h"
#include "../generated/tx.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Token lookup ───────────────────────────────────────────────────── */

static int event_name_to_token(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "TX_INITIATED")  == 0) return TX_INITIATED;
    if (strcmp(name, "TX_AUTHORIZED") == 0) return TX_AUTHORIZED;
    if (strcmp(name, "TX_SETTLED")    == 0) return TX_SETTLED;
    if (strcmp(name, "TX_DECLINED")   == 0) return TX_DECLINED;
    if (strcmp(name, "TX_REVERSED")   == 0) return TX_REVERSED;
    return -1;
}

/* ── Aggregate helpers ──────────────────────────────────────────────── */

static void merge_tx_into_stats(TxStats *s, const TxAttrs *t) {
    s->total_transactions++;
    if (t->settled)  s->settled++;
    if (t->declined) s->declined++;
    if (t->reversed) s->reversed++;
    s->total_duration_ms += (long long)(t->duration_seconds * 1000.0);
    if (t->sla_breached) s->sla_breaches++;
    strncpy(s->last_tx_id,            t->tx_id,          sizeof(s->last_tx_id)   - 1);
    strncpy(s->last_status,           t->final_status,   sizeof(s->last_status)  - 1);
    s->last_duration_seconds = t->duration_seconds;
    s->last_sla_breached     = t->sla_breached;
}

/* ── Thread-local speculative-prefix flag ───────────────────────────── */

static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(txpstate      *ps,
                            txpstate      *completed,
                            TXSTYPE const *result)
{
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}

/* ── stream_grammar_* implementation ────────────────────────────────── */

void *stream_grammar_new_parser(void) {
    return txpstate_new();
}

void stream_grammar_delete_parser(void *ps) {
    if (ps) txpstate_delete((txpstate *)ps);
}

void *stream_grammar_create_ctx(void) {
    return calloc(1, sizeof(TxCtx));
}

void stream_grammar_destroy_ctx(void *ctx) {
    free(ctx);
}

void *stream_grammar_create_aggregate(void) {
    return calloc(1, sizeof(TxStats));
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

    TXSTYPE val;
    memset(&val, 0, sizeof(val));
    strncpy(val.event.tx_id, subject_id, sizeof(val.event.tx_id) - 1);
    val.event.ts = (long long)timestamp_ms;

    TXLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    TxCtx *tctx = (TxCtx *)ctx;
    txpstate_set_prefix_callback((txpstate *)ps, on_valid_prefix);

    g_snapshot_updated    = 0;
    tctx->suppress_output = 1;

    int rc = txpush_parse((txpstate *)ps, token, &val, &loc, ctx);

    tctx->suppress_output = 0;

    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}

void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_tx_into_stats((TxStats *)agg,
                        &((TxCtx *)ctx)->latest_tx);
}

int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz) {
    const TxStats *s = (const TxStats *)agg;
    if (!s || !buf || buf_sz <= 0) return 0;

    int n = snprintf(buf, (size_t)buf_sz,
        "{"
        "\"totalTransactions\":%d,"
        "\"settled\":%d,"
        "\"declined\":%d,"
        "\"reversed\":%d,"
        "\"slaBreaches\":%d,"
        "\"totalDurationMs\":%lld,"
        "\"lastTxId\":\"%s\","
        "\"lastStatus\":\"%s\","
        "\"lastDurationSeconds\":%.3f,"
        "\"lastSlaBreached\":%s"
        "}",
        s->total_transactions,
        s->settled,
        s->declined,
        s->reversed,
        s->sla_breaches,
        s->total_duration_ms,
        s->last_tx_id,
        s->last_status,
        s->last_duration_seconds,
        s->last_sla_breached ? "true" : "false"
    );

    return (n > 0 && n < buf_sz) ? n : 0;
}

/* ── Benchmark helpers ──────────────────────────────────────────────── */

const char *stream_grammar_name(void) {
    return "tx";
}

const char **stream_grammar_bench_events(void) {
    static const char *events[] = {
        "TX_INITIATED",
        "TX_AUTHORIZED",
        "TX_SETTLED",
        NULL
    };
    return events;
}
