# Generic Streaming Runtime (`stream_monitor.c`)

## Overview

`src/stream_monitor.c` is the **grammar-agnostic runtime layer** of the streaming monitor. It:

- Manages the **per-subject session map**: a hash table mapping subject IDs to independent parser states
- Implements the **public C API** (`stream_monitor_api.h`): `stream_session_create`, `push_named`, `get_snapshot_json`, `stream_session_destroy`
- Delegates all grammar-specific work (token resolution, push parsing, attribute merging, JSON serialisation) to the **grammar plugin** (`stream_grammar.h`)

This file is never modified when switching grammars. It knows nothing about token names, attribute struct types, or Bison-generated functions. All knowledge of these lives in the plugin.

---

## Data Structures

### `SubjectSession`

One `SubjectSession` is allocated per unique `subjectId` that appears in the event stream.

```c
typedef struct SubjectSession {
    char  subject_id[64];   /* null-terminated subject identifier */
    void *ps;               /* opaque parser state (plugin-owned: monpstate*, txpstate*, etc.) */
    void *ctx;              /* opaque per-subject context (plugin-owned: MonCtx*, TxCtx*, etc.) */
    int   completed;        /* 1 once the subject's phrase has been recognised */
    int   dead;             /* 1 once the subject has issued a parse error */
} SubjectSession;
```

**`ps`** is the push-parser state returned by `stream_grammar_new_parser()`. It holds the LALR state stack, value stack, and location stack for this subject's event sequence. Each subject has an independent stack — events from other subjects do not affect it.

**`ctx`** is the per-subject context struct (e.g., `MonCtx`) returned by `stream_grammar_create_ctx()`. Grammar actions write computed attribute values into the `latest_*` field of this struct when a phrase completes.

**`completed`** and **`dead`** are set to `1` permanently once the subject reaches its terminal state (phrase recognised or parse error). All subsequent events for a completed or dead subject are silently ignored via the fast-path check in `stream_session_push_named`.

### `SubjectMap`

An open-addressing hash table with 256 slots and linear probing.

```c
#define SUBJECT_MAP_SIZE 256
#define SUBJECT_MAP_MASK (SUBJECT_MAP_SIZE - 1)

typedef struct {
    SubjectSession *slots[SUBJECT_MAP_SIZE];   /* NULL = empty slot */
    int             count;
} SubjectMap;
```

**Hash function (djb2):**
```c
static unsigned int map_hash(const char *s) {
    unsigned int h = 5381u;
    while (*s) h = ((h << 5) + h) ^ (unsigned char)*s++;
    return h & SUBJECT_MAP_MASK;
}
```

djb2 is a simple, fast, collision-resistant hash function well suited to short string keys. The XOR variant (`^`) is used rather than the additive variant (`+`) for slightly better avalanche behaviour.

**Collision resolution:** linear probing with wrap-around. On insertion, if slot `hash(key)` is occupied by a different key, probes `hash+1`, `hash+2`, ... (mod 256) until an empty slot is found.

**Capacity:** 256 slots. The benchmark uses 100 subjects per session wave (39% load factor), which is well within the safe range for linear probing (below 70% load factor is the typical recommendation for acceptable performance). For production use with more subjects, a dynamic hash table would be needed.

**Deletion:** subjects are never removed from the map — `completed` and `dead` flags mark them as inactive but their slot remains occupied. This means the effective capacity decreases monotonically over the session's lifetime. For the benchmark use case (known bounded subject counts), this is not a problem. For long-running sessions with many subjects cycling through, a more sophisticated data structure would be required.

### `MultiSession`

The top-level session object, allocated by `stream_session_create` and freed by `stream_session_destroy`.

```c
typedef struct MultiSession {
    SubjectMap subjects;      /* all active subject sessions */
    void      *aggregate;     /* plugin-owned aggregate (LogStats*, TxStats*, etc.) */
    int        has_snapshot;  /* 1 after at least one phrase has been recognised */
} MultiSession;
```

**`aggregate`** is a single grammar-plugin-owned accumulator that holds the session-wide KPIs. It is updated by `stream_grammar_merge_result` after each phrase completion.

**`has_snapshot`** guards `stream_session_get_snapshot_json`: if no phrase has completed, the function returns `0` immediately without calling into the plugin.

---

## Session Lifecycle

### `stream_session_create`

```c
STREAM_MONITOR_API void *stream_session_create(void) {
    MultiSession *ms = (MultiSession *)calloc(1, sizeof(MultiSession));
    if (!ms) return NULL;
    ms->aggregate = stream_grammar_create_aggregate();
    if (!ms->aggregate) { free(ms); return NULL; }
    return ms;
}
```

Allocates a zeroed `MultiSession` (zeroing initialises all `SubjectMap` slot pointers to `NULL`) and asks the plugin to allocate the aggregate. Returns the session handle as an opaque `void *`.

The caller (e.g., `StreamWorkerService` in .NET, or a test driver) stores this handle and passes it to all subsequent API calls.

### `stream_session_destroy`

```c
STREAM_MONITOR_API void stream_session_destroy(void *session) {
    MultiSession *ms = (MultiSession *)session;
    if (!ms) return;
    map_free(&ms->subjects);
    stream_grammar_destroy_aggregate(ms->aggregate);
    free(ms);
}
```

`map_free` iterates all 256 slots and frees any non-NULL `SubjectSession` by calling `stream_grammar_delete_parser(ss->ps)` and `stream_grammar_destroy_ctx(ss->ctx)` before freeing the `SubjectSession` itself. The plugin is responsible for knowing how to free its own opaque handles.

Safe to call with `NULL` (guarded by `if (!ms) return`).

---

## Event Processing: `stream_session_push_named`

```c
STREAM_MONITOR_API int stream_session_push_named(
    void       *session,
    const char *event_name,
    const char *subject_id,
    int64_t     timestamp_ms)
```

This is the hot path — called once per incoming event.

### Full Annotated Implementation

```c
STREAM_MONITOR_API int stream_session_push_named(void *session,
                                                  const char *event_name,
                                                  const char *subject_id,
                                                  int64_t timestamp_ms)
{
    MultiSession *ms = (MultiSession *)session;

    // Guard: null session or missing fields
    if (!ms || !subject_id || !event_name) return STREAM_PUSH_REJECT;

    // 1. Look up or create the SubjectSession for this subject
    SubjectSession *ss = map_get_or_create(&ms->subjects, subject_id);
    if (!ss) return STREAM_PUSH_REJECT;   // map full or OOM

    // 2. Fast-path: skip already-terminal subjects
    if (ss->completed || ss->dead) return STREAM_PUSH_MORE;

    // 3. Delegate to plugin
    int result = stream_grammar_push_event(
        ss->ps, event_name, subject_id, timestamp_ms, ss->ctx);

    // 4. Handle result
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
```

### Step-by-Step Trace

**Step 1: Subject lookup**

`map_get_or_create` computes `djb2(subject_id) & 0xFF` and probes the 256-slot table:
- If an empty slot is found, a new `SubjectSession` is allocated. The plugin creates `ss->ps` (via `stream_grammar_new_parser`) and `ss->ctx` (via `stream_grammar_create_ctx`).
- If the subject_id matches an existing slot, that `SubjectSession` is returned.

The hash map lookup is O(1) average-case (constant number of probes at low load factor).

**Step 2: Terminal subject fast-path**

Once a subject has completed (`ss->completed = 1`) or errored (`ss->dead = 1`), all subsequent events for that subject are discarded immediately and `STREAM_PUSH_MORE` is returned. This avoids a useless call into the plugin.

Note: returning `STREAM_PUSH_MORE` for a completed subject (rather than, say, a new `STREAM_PUSH_IGNORE` code) keeps the caller API simple. The caller can check `completed` status at the `MultiSession` level by counting `STREAM_PUSH_SNAPSHOT` returns.

**Step 3: Plugin delegation**

`stream_grammar_push_event` is the grammar-specific hot path. It resolves the event name, constructs the semantic value, and calls `yypush_parse`. It returns one of three codes.

**Step 4: Result handling**

- `STREAM_PUSH_SNAPSHOT`: the phrase is complete. The runtime immediately calls `stream_grammar_merge_result` to fold the completed phrase attributes into the session aggregate, then marks the subject completed. This all happens synchronously in the same `push_named` call.
- `STREAM_PUSH_REJECT`: the subject's parser issued a syntax error. The subject is permanently marked dead.
- `STREAM_PUSH_MORE`: normal continuation.

---

## Snapshot Retrieval: `stream_session_get_snapshot_json`

```c
STREAM_MONITOR_API int stream_session_get_snapshot_json(void *session,
                                                         char *buf,
                                                         int   buf_sz)
{
    MultiSession *ms = (MultiSession *)session;
    if (!ms || !buf || buf_sz <= 0 || !ms->has_snapshot) return 0;
    return stream_grammar_get_snapshot_json(ms->aggregate, buf, buf_sz);
}
```

This function is intentionally thin: it guards against null/empty state and then delegates entirely to the plugin. The runtime does not know the JSON schema; it only knows the buffer location and size.

**`STREAM_SNAPSHOT_JSON_MAX`** (defined in `stream_monitor_api.h` as 4096 bytes) is the recommended minimum buffer size for callers. The plugin's `snprintf` call will truncate if the actual JSON exceeds this size, returning `0` to indicate truncation.

---

## Subject Map: `map_get_or_create`

```c
static SubjectSession *map_get_or_create(SubjectMap *m, const char *subject_id)
{
    unsigned int idx = map_hash(subject_id);

    for (int i = 0; i < SUBJECT_MAP_SIZE; i++) {
        int slot = (idx + i) & SUBJECT_MAP_MASK;   /* linear probe with wrap */

        if (!m->slots[slot]) {
            /* Empty slot: allocate new subject session */
            SubjectSession *ss = (SubjectSession *)calloc(1, sizeof(SubjectSession));
            if (!ss) return NULL;

            strncpy(ss->subject_id, subject_id, sizeof(ss->subject_id) - 1);
            ss->ps  = stream_grammar_new_parser();
            ss->ctx = stream_grammar_create_ctx();

            if (!ss->ps || !ss->ctx) {
                /* Cleanup on plugin allocation failure */
                stream_grammar_delete_parser(ss->ps);
                stream_grammar_destroy_ctx(ss->ctx);
                free(ss);
                return NULL;
            }

            m->slots[slot] = ss;
            m->count++;
            return ss;
        }

        if (strcmp(m->slots[slot]->subject_id, subject_id) == 0) {
            return m->slots[slot];   /* found existing subject */
        }
        /* else: collision with different subject — continue probing */
    }

    return NULL;   /* map full (all 256 slots occupied) */
}
```

**Worst case:** O(SUBJECT_MAP_SIZE) = O(256) if all slots are occupied by different subjects. At the benchmark's 100-subject-per-session load, the expected probe count is approximately 1/(1 - 100/256) ≈ 1.64 probes on average (formula for linear probing: `1 / (1 - α)` where `α` is the load factor).

**OOM handling:** If `calloc` fails or the plugin returns `NULL` for `new_parser` or `create_ctx`, the function frees any partially-allocated resources and returns `NULL`. The caller (`stream_session_push_named`) returns `STREAM_PUSH_REJECT` in this case.

---

## Invariants and Guarantees

### What the Runtime Guarantees to the Plugin

1. `stream_grammar_push_event` is **never called** for a subject after it returns `STREAM_PUSH_SNAPSHOT` or `STREAM_PUSH_REJECT` — the `completed`/`dead` flags ensure this.

2. `stream_grammar_merge_result` is called **exactly once** per `STREAM_PUSH_SNAPSHOT` return, immediately in the same `push_named` call, before the function returns. The plugin can rely on this ordering.

3. `stream_grammar_delete_parser` and `stream_grammar_destroy_ctx` are called for **every** subject session that was successfully created, even if the subject died or the session was destroyed before the subject completed.

4. `stream_grammar_destroy_aggregate` is called **exactly once** per session, in `stream_session_destroy`.

### What the Runtime Does NOT Guarantee

1. **Thread safety within a single session**: a `MultiSession` must not be shared across threads simultaneously. The caller is responsible for serialisation (e.g., the `BackgroundService` pattern, which processes events on a single reader thread).

2. **Subject ordering**: events for different subjects may be pushed in any interleaved order. The runtime routes each event to the correct `SubjectSession` regardless of order.

3. **Subject count bounds**: if more than 256 unique subjects push events to the same session, `map_get_or_create` returns `NULL` for all subjects beyond the 256th, and those events return `STREAM_PUSH_REJECT`.

---

## The Two-Level ABI Design

The runtime participates in two ABI layers:

```
External caller (e.g., .NET via P/Invoke)
    |
    |  stream_monitor_api.h  (4 functions, grammar-agnostic, stable)
    v
stream_monitor.c  (generic runtime)
    |
    |  stream_grammar.h  (11 functions, grammar-agnostic, stable)
    v
*_plugin.c  (grammar-specific implementation)
    |
    |  Bison-generated API  (grammar-specific, changes with grammar)
    v
generated/*.tab.c  (LALR parser, attribute actions)
```

The benefit: the external caller's ABI (`stream_monitor_api.h`) is perfectly stable. The grammar can be changed by dropping a new DLL, and no .NET code changes. The internal runtime-plugin interface (`stream_grammar.h`) is also stable — it never changes. Only the grammar files and plugin files are grammar-specific.

This two-level design means that even if the thesis adds a fourth grammar, the entire .NET host, `stream_monitor.c`, `stream_monitor_api.h`, and `stream_grammar.h` remain unchanged.
