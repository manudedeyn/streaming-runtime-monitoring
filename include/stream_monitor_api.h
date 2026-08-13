#pragma once

/*
 * stream_monitor_api.h — Generic ABI for speculative-prefix streaming parsers.
 *
 * This header is the only contract between the Azure Function host and the
 * grammar DLL.  Any grammar compiled with the custom Bison skeleton can expose
 * this API; the Function layer never changes when the grammar changes.
 *
 * To swap in a different grammar:
 *   1. Build a new DLL that implements the four exported symbols below.
 *   2. Drop it next to the Function host as stream_monitor.dll.
 *   3. Done — no C# changes required.
 *
 * Architecture
 * ────────────
 * One stream session wraps a single, long-running push-parser state.  Events
 * are fed in arrival order via stream_session_push_named.  The custom Bison
 * skeleton performs speculative parsing: after each token shift it clones the
 * parser state, pushes EOF to the clone, and fires a registered callback if
 * the clone accepts.  When the callback fires the live parser has completed
 * its own default reductions, so ctx->latest_attributes holds the fully
 * computed attribute values.  The DLL serialises those attributes to JSON and
 * makes them available via stream_session_get_snapshot_json.
 *
 * Thread safety
 * ─────────────
 * Sessions are independent; different sessions on different threads are safe.
 * A single session must not be shared across threads simultaneously.
 */

#ifdef STREAM_MONITOR_STATIC
#  define STREAM_MONITOR_API
#elif defined(STREAM_MONITOR_EXPORTS)
#  define STREAM_MONITOR_API __declspec(dllexport)
#else
#  define STREAM_MONITOR_API __declspec(dllimport)
#endif

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Push-result codes ──────────────────────────────────────────────── */
#define STREAM_PUSH_REJECT    1   /* invalid event sequence (parse error)    */
#define STREAM_PUSH_MORE      2   /* valid prefix so far — send next event   */
#define STREAM_PUSH_SNAPSHOT  3   /* phrase completed; call get_snapshot_json */

/* Recommended minimum buffer size for stream_session_get_snapshot_json. */
#define STREAM_SNAPSHOT_JSON_MAX 4096

/* ── Session lifecycle ──────────────────────────────────────────────── */

/* Allocate and initialise a new streaming session.
   Returns an opaque handle; NULL on allocation failure. */
STREAM_MONITOR_API void *stream_session_create(void);

/* Release all resources.  Safe to call with NULL. */
STREAM_MONITOR_API void  stream_session_destroy(void *session);

/* ── Feeding events ─────────────────────────────────────────────────── */

/* Push one event by name into the streaming session.
   event_name  : canonical name understood by this grammar's DLL
                 (e.g. "ORDER_CREATED", "TRANSACTION_STARTED" — grammar-defined)
   subject_id  : null-terminated identifier for the entity being monitored
                 (max 63 chars; grammar decides how to use it)
   timestamp_ms: event time as epoch milliseconds

   Returns:
     STREAM_PUSH_SNAPSHOT  — a complete phrase was recognised; call
                             stream_session_get_snapshot_json to read attributes
     STREAM_PUSH_MORE      — valid prefix so far; send more events
     STREAM_PUSH_REJECT    — invalid event sequence; session is now dead

   After REJECT no further events should be pushed. */
STREAM_MONITOR_API int stream_session_push_named(void       *session,
                                                  const char *event_name,
                                                  const char *subject_id,
                                                  int64_t     timestamp_ms);

/* ── Retrieving computed attributes ─────────────────────────────────── */

/* Serialise the latest computed attributes to a null-terminated JSON string.
   Returns the number of bytes written (excluding the null terminator), or 0
   if no phrase has completed yet or if buf is too small.
   buf must be at least buf_sz bytes; callers should provide at least
   STREAM_SNAPSHOT_JSON_MAX bytes to avoid truncation. */
STREAM_MONITOR_API int stream_session_get_snapshot_json(void  *session,
                                                         char  *buf,
                                                         int    buf_sz);

#ifdef __cplusplus
}
#endif
