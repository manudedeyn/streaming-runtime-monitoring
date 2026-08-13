/*
 * stream_monitor.c — Generic multi-subject streaming monitor runtime.
 *
 * This file knows nothing about the grammar, token names, or attribute types.
 * All grammar-specific logic is delegated to stream_grammar_* functions
 * implemented in a separate plugin file (e.g. mon_plugin.c).
 *
 * Architecture
 * ────────────
 * MultiSession
 *   subjects[]  ── hash map: subjectId → SubjectSession
 *   aggregate   ── opaque grammar-owned accumulator (void *)
 *   has_snapshot── set once at least one phrase has been recognised
 *
 * SubjectSession
 *   ps          ── opaque parser state (void *, grammar-owned)
 *   ctx         ── opaque per-subject context (void *, grammar-owned)
 *   completed   ── 1 once the subject's phrase has been recognised
 *   dead        ── 1 if the subject's parser issued a REJECT
 *
 * On each push_named call:
 *   1. Look up (or create) the SubjectSession for subjectId.
 *   2. Delegate to stream_grammar_push_event.
 *   3. On SNAPSHOT: merge ctx into aggregate, mark subject completed.
 *   4. On REJECT: mark subject dead.
 *
 * To adapt to a different grammar, replace the plugin file only.
 * This file and stream_monitor_api.h never change.
 */

#include "../include/stream_monitor_api.h"
#include "../include/stream_grammar.h"

#include <stdlib.h>
#include <string.h>

/* ── Simple open-addressing hash map for subject sessions ─────────── */
#define SUBJECT_MAP_SIZE 256
#define SUBJECT_MAP_MASK (SUBJECT_MAP_SIZE - 1)

typedef struct SubjectSession {
    char  subject_id[64];
    void *ps;
    void *ctx;
    int   completed;
    int   dead;
} SubjectSession;

typedef struct {
    SubjectSession *slots[SUBJECT_MAP_SIZE];
    int             count;
} SubjectMap;

static unsigned int map_hash(const char *s) {
    unsigned int h = 5381u;
    while (*s) h = ((h << 5) + h) ^ (unsigned char)*s++;
    return h & SUBJECT_MAP_MASK;
}

/* Look up or create a SubjectSession for subject_id. Returns NULL on OOM or full map. */
static SubjectSession *map_get_or_create(SubjectMap *m, const char *subject_id) {
    unsigned int idx = map_hash(subject_id);
    for (int i = 0; i < SUBJECT_MAP_SIZE; i++) {
        int slot = (idx + i) & SUBJECT_MAP_MASK;
        if (!m->slots[slot]) {
            SubjectSession *ss = (SubjectSession *)calloc(1, sizeof(SubjectSession));
            if (!ss) return NULL;
            strncpy(ss->subject_id, subject_id, sizeof(ss->subject_id) - 1);
            ss->ps  = stream_grammar_new_parser();
            ss->ctx = stream_grammar_create_ctx();
            if (!ss->ps || !ss->ctx) {
                stream_grammar_delete_parser(ss->ps);
                stream_grammar_destroy_ctx(ss->ctx);
                free(ss);
                return NULL;
            }
            m->slots[slot] = ss;
            m->count++;
            return ss;
        }
        if (strcmp(m->slots[slot]->subject_id, subject_id) == 0)
            return m->slots[slot];
    }
    return NULL;   /* map full */
}

static void map_free(SubjectMap *m) {
    for (int i = 0; i < SUBJECT_MAP_SIZE; i++) {
        if (m->slots[i]) {
            stream_grammar_delete_parser(m->slots[i]->ps);
            stream_grammar_destroy_ctx(m->slots[i]->ctx);
            free(m->slots[i]);
            m->slots[i] = NULL;
        }
    }
    m->count = 0;
}

/* ── Multi-subject session ──────────────────────────────────────────── */
typedef struct MultiSession {
    SubjectMap subjects;
    void      *aggregate;
    int        has_snapshot;
} MultiSession;

/* ── Session lifecycle ──────────────────────────────────────────────── */

STREAM_MONITOR_API void *stream_session_create(void) {
    MultiSession *ms = (MultiSession *)calloc(1, sizeof(MultiSession));
    if (!ms) return NULL;
    ms->aggregate = stream_grammar_create_aggregate();
    if (!ms->aggregate) { free(ms); return NULL; }
    return ms;
}

STREAM_MONITOR_API void stream_session_destroy(void *session) {
    MultiSession *ms = (MultiSession *)session;
    if (!ms) return;
    map_free(&ms->subjects);
    stream_grammar_destroy_aggregate(ms->aggregate);
    free(ms);
}

/* ── Public API ─────────────────────────────────────────────────────── */

STREAM_MONITOR_API int stream_session_push_named(void       *session,
                                                  const char *event_name,
                                                  const char *subject_id,
                                                  int64_t     timestamp_ms)
{
    MultiSession *ms = (MultiSession *)session;
    if (!ms || !subject_id || !event_name) return STREAM_PUSH_REJECT;

    SubjectSession *ss = map_get_or_create(&ms->subjects, subject_id);
    if (!ss) return STREAM_PUSH_REJECT;

    /* Skip events for subjects whose order already completed or was rejected */
    if (ss->completed || ss->dead) return STREAM_PUSH_MORE;

    int result = stream_grammar_push_event(
        ss->ps, event_name, subject_id, timestamp_ms, ss->ctx);

    switch (result) {
        case STREAM_PUSH_SNAPSHOT:
            stream_grammar_merge_result(ms->aggregate, ss->ctx);
            ss->completed    = 1;
            ms->has_snapshot = 1;
            return STREAM_PUSH_SNAPSHOT;

        case STREAM_PUSH_REJECT:
            ss->dead = 1;
            return STREAM_PUSH_REJECT;

        default:
            return STREAM_PUSH_MORE;
    }
}

STREAM_MONITOR_API int stream_session_get_snapshot_json(void *session,
                                                         char *buf,
                                                         int   buf_sz)
{
    MultiSession *ms = (MultiSession *)session;
    if (!ms || !buf || buf_sz <= 0 || !ms->has_snapshot) return 0;
    return stream_grammar_get_snapshot_json(ms->aggregate, buf, buf_sz);
}
