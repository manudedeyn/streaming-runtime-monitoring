#pragma once
/*
 * stream_grammar.h — Plugin interface between the generic streaming runtime
 * (stream_monitor.c) and a grammar-specific implementation (e.g. mon_plugin.c).
 *
 * Any grammar compiled with the custom Bison skeleton can implement this
 * interface and be dropped into the build without touching stream_monitor.c.
 *
 * All parser/context/aggregate handles are opaque void pointers owned by the
 * plugin.  The runtime never dereferences them directly.
 *
 * To adapt to a different grammar:
 *   1. Write a new .y grammar file.
 *   2. Write a corresponding *_plugin.c that implements these nine functions.
 *   3. Replace mon_plugin.c in the build.
 *   4. stream_monitor.c and stream_monitor_api.h never change.
 */

#include "stream_monitor_api.h"   /* for STREAM_PUSH_* codes and int64_t */

#ifdef __cplusplus
extern "C" {
#endif

/* ── Parser-instance lifecycle ──────────────────────────────────────── */

/* Allocate a new per-subject push-parser state.  Returns NULL on failure. */
void *stream_grammar_new_parser(void);

/* Release the parser state returned by stream_grammar_new_parser. */
void  stream_grammar_delete_parser(void *ps);

/* ── Per-subject context lifecycle ──────────────────────────────────── */

/* Allocate a fresh per-subject context (attribute scratch-pad).
   Returns NULL on failure. */
void *stream_grammar_create_ctx(void);

/* Release the context returned by stream_grammar_create_ctx. */
void  stream_grammar_destroy_ctx(void *ctx);

/* ── Aggregate lifecycle ─────────────────────────────────────────────── */

/* Allocate the session-wide aggregate (accumulates results across subjects).
   Returns NULL on failure. */
void *stream_grammar_create_aggregate(void);

/* Release the aggregate returned by stream_grammar_create_aggregate. */
void  stream_grammar_destroy_aggregate(void *agg);

/* ── Event processing ────────────────────────────────────────────────── */

/* Push one named event into ps for subject_id at timestamp_ms.
   ctx is the per-subject context allocated by stream_grammar_create_ctx.
   Returns:
     STREAM_PUSH_SNAPSHOT — phrase complete; call merge_result then get_snapshot_json
     STREAM_PUSH_MORE     — valid prefix so far; push next event
     STREAM_PUSH_REJECT   — invalid event sequence; subject is dead */
int stream_grammar_push_event(void       *ps,
                               const char *event_name,
                               const char *subject_id,
                               int64_t     timestamp_ms,
                               void       *ctx);

/* ── Result aggregation ──────────────────────────────────────────────── */

/* Called immediately after push_event returns STREAM_PUSH_SNAPSHOT.
   Merges the completed phrase attributes from ctx into agg. */
void stream_grammar_merge_result(void *agg, void *ctx);

/* ── Snapshot serialisation ──────────────────────────────────────────── */

/* Serialise the current aggregate state to a null-terminated JSON string in buf.
   Returns bytes written (excluding null), or 0 on error or empty aggregate. */
int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz);

/* ── Benchmark helpers (used only by bench.c) ────────────────────────── */

/* Human-readable grammar name, e.g. "order", "tx", "pipeline".
   Returns a string literal — caller must NOT free. */
const char *stream_grammar_name(void);

/* Null-terminated array of event names forming the grammar's nominal
   success (happy-path) sequence.  Used by bench.c to drive synthetic load.
   Returns a pointer to a static array — caller must NOT free. */
const char **stream_grammar_bench_events(void);

#ifdef __cplusplus
}
#endif
