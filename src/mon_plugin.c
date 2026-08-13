/*
 * mon_plugin.c — Grammar plugin for the order-lifecycle monitor.
 *
 * Implements the stream_grammar_* interface (stream_grammar.h) for
 * the mon.y grammar (api.prefix {mon}).
 *
 * Token set:
 *   ORDER_CREATED, PAYMENT_AUTHORIZED, PAYMENT_FAILED,
 *   INVENTORY_RESERVED, INVENTORY_UNAVAILABLE,
 *   SHIPMENT_CREATED, ORDER_COMPLETED, ORDER_CANCELLED
 *
 * To use a different grammar, replace this file in the build.
 * stream_monitor.c and stream_monitor_api.h never change.
 */

#include "../include/stream_grammar.h"
#include "../generated/mon.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Token lookup ───────────────────────────────────────────────────── */

static int event_name_to_token(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "ORDER_CREATED")         == 0) return ORDER_CREATED;
    if (strcmp(name, "PAYMENT_AUTHORIZED")    == 0) return PAYMENT_AUTHORIZED;
    if (strcmp(name, "PAYMENT_FAILED")        == 0) return PAYMENT_FAILED;
    if (strcmp(name, "INVENTORY_RESERVED")    == 0) return INVENTORY_RESERVED;
    if (strcmp(name, "INVENTORY_UNAVAILABLE") == 0) return INVENTORY_UNAVAILABLE;
    if (strcmp(name, "SHIPMENT_CREATED")      == 0) return SHIPMENT_CREATED;
    if (strcmp(name, "ORDER_COMPLETED")       == 0) return ORDER_COMPLETED;
    if (strcmp(name, "ORDER_CANCELLED")       == 0) return ORDER_CANCELLED;
    return -1;
}

/* ── Aggregate helpers ──────────────────────────────────────────────── */

static void merge_order_into_stats(LogStats *s, const OrderAttrs *o) {
    s->total_orders++;
    if (o->success)           s->completed_orders++;
    if (o->payment_failure)   s->payment_failures++;
    if (o->inventory_failure) s->inventory_failures++;
    if (o->cancelled)         s->cancelled_orders++;
    s->total_duration_ms += (long long)(o->duration_seconds * 1000.0);
    if (o->sla_breached)      s->sla_breaches++;
    strncpy(s->last_order_id, o->order_id,     sizeof(s->last_order_id) - 1);
    strncpy(s->last_status,   o->final_status, sizeof(s->last_status)   - 1);
    s->last_duration_seconds = o->duration_seconds;
    s->last_sla_breached     = o->sla_breached;
}

/* ── Thread-local speculative-prefix flag ───────────────────────────── */
/*
 * The custom Bison skeleton calls on_valid_prefix from inside monpush_parse,
 * at a point where the parser's state and value stacks are transiently
 * inconsistent (value stack incremented, state stack not yet).  Reading
 * attribute values here would yield incorrect results.
 *
 * Solution: only set a flag.  After monpush_parse returns, both stacks are
 * consistent and ctx->latest_order holds the correct completed attributes.
 *
 * The flag is thread-local so concurrent calls from different threads
 * (different subjects or different sessions) never interfere.
 */
static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(monpstate      *ps,
                            monpstate      *completed,
                            MONSTYPE const *result)
{
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}

/* ── Parser-instance lifecycle ──────────────────────────────────────── */

void *stream_grammar_new_parser(void) {
    return monpstate_new();
}

void stream_grammar_delete_parser(void *ps) {
    if (ps) monpstate_delete((monpstate *)ps);
}

/* ── Per-subject context lifecycle ──────────────────────────────────── */

void *stream_grammar_create_ctx(void) {
    return calloc(1, sizeof(MonCtx));
}

void stream_grammar_destroy_ctx(void *ctx) {
    free(ctx);
}

/* ── Aggregate lifecycle ─────────────────────────────────────────────── */

void *stream_grammar_create_aggregate(void) {
    return calloc(1, sizeof(LogStats));
}

void stream_grammar_destroy_aggregate(void *agg) {
    free(agg);
}

/* ── Event processing ────────────────────────────────────────────────── */

int stream_grammar_push_event(void       *ps,
                               const char *event_name,
                               const char *subject_id,
                               int64_t     timestamp_ms,
                               void       *ctx)
{
    int token = event_name_to_token(event_name);
    if (token < 0) return STREAM_PUSH_REJECT;

    MONSTYPE val;
    memset(&val, 0, sizeof(val));
    strncpy(val.event.order_id, subject_id, sizeof(val.event.order_id) - 1);
    val.event.ts = (long long)timestamp_ms;

    MONLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    MonCtx *mctx = (MonCtx *)ctx;
    monpstate_set_prefix_callback((monpstate *)ps, on_valid_prefix);

    g_snapshot_updated    = 0;
    mctx->suppress_output = 1;

    int rc = monpush_parse((monpstate *)ps, token, &val, &loc, ctx);

    mctx->suppress_output = 0;

    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}

/* ── Result aggregation ──────────────────────────────────────────────── */

void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_order_into_stats((LogStats *)agg,
                           &((MonCtx *)ctx)->latest_order);
}

/* ── Snapshot serialisation ──────────────────────────────────────────── */

int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz) {
    const LogStats *s = (const LogStats *)agg;
    if (!s || !buf || buf_sz <= 0) return 0;

    int n = snprintf(buf, (size_t)buf_sz,
        "{"
        "\"totalPhrases\":%d,"
        "\"completedOrders\":%d,"
        "\"cancelledOrders\":%d,"
        "\"paymentFailures\":%d,"
        "\"inventoryFailures\":%d,"
        "\"slaBreaches\":%d,"
        "\"totalDurationMs\":%lld,"
        "\"lastSubjectId\":\"%s\","
        "\"lastStatus\":\"%s\","
        "\"lastDurationSeconds\":%.3f,"
        "\"lastSlaBreached\":%s"
        "}",
        s->total_orders,
        s->completed_orders,
        s->cancelled_orders,
        s->payment_failures,
        s->inventory_failures,
        s->sla_breaches,
        s->total_duration_ms,
        s->last_order_id,
        s->last_status,
        s->last_duration_seconds,
        s->last_sla_breached ? "true" : "false"
    );

    return (n > 0 && n < buf_sz) ? n : 0;
}

/* ── Benchmark helpers ──────────────────────────────────────────────── */

const char *stream_grammar_name(void) {
    return "order";
}

const char **stream_grammar_bench_events(void) {
    static const char *events[] = {
        "ORDER_CREATED",
        "PAYMENT_AUTHORIZED",
        "INVENTORY_RESERVED",
        "SHIPMENT_CREATED",
        "ORDER_COMPLETED",
        NULL
    };
    return events;
}
