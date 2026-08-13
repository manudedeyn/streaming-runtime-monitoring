# Grammar Plugin Interface (`stream_grammar.h`)

## Purpose

The plugin interface is the internal contract between the **generic streaming runtime** (`stream_monitor.c`) and a **grammar-specific implementation** (`*_plugin.c`). It decouples the runtime completely from any knowledge of grammar types, token names, or attribute structures.

The runtime calls the plugin through 11 C functions declared in `include/stream_grammar.h`. A new grammar requires only a new `.y` file and a new plugin `.c` file — `stream_monitor.c` and `stream_monitor_api.h` are never modified.

---

## The Full Interface

```c
// ── Parser-instance lifecycle ────────────────────────────────────────
void *stream_grammar_new_parser(void);
void  stream_grammar_delete_parser(void *ps);

// ── Per-subject context lifecycle ────────────────────────────────────
void *stream_grammar_create_ctx(void);
void  stream_grammar_destroy_ctx(void *ctx);

// ── Session-wide aggregate lifecycle ─────────────────────────────────
void *stream_grammar_create_aggregate(void);
void  stream_grammar_destroy_aggregate(void *agg);

// ── Event processing ─────────────────────────────────────────────────
int stream_grammar_push_event(void       *ps,
                               const char *event_name,
                               const char *subject_id,
                               int64_t     timestamp_ms,
                               void       *ctx);

// ── Result aggregation ───────────────────────────────────────────────
void stream_grammar_merge_result(void *agg, void *ctx);

// ── Snapshot serialisation ───────────────────────────────────────────
int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz);

// ── Benchmark helpers (bench.c only) ─────────────────────────────────
const char  *stream_grammar_name(void);
const char **stream_grammar_bench_events(void);
```

All handles (`void *ps`, `void *ctx`, `void *agg`) are opaque pointers. The runtime allocates them by calling the plugin's `new_*` / `create_*` functions and frees them by calling the corresponding `delete_*` / `destroy_*` functions. The runtime never dereferences them directly.

---

## Function-by-Function Reference

### `stream_grammar_new_parser`

```c
void *stream_grammar_new_parser(void);
```

Allocates and returns a new, initialised push-parser state for this grammar. The returned pointer is opaque to the runtime.

**Implementation:** call the Bison-generated `yypstate_new()` (with the grammar's prefix):
```c
// mon_plugin.c
void *stream_grammar_new_parser(void) {
    return monpstate_new();
}

// tx_plugin.c
void *stream_grammar_new_parser(void) {
    return txpstate_new();
}
```

Returns `NULL` on allocation failure. The runtime checks for `NULL` and aborts the subject session creation.

---

### `stream_grammar_delete_parser`

```c
void stream_grammar_delete_parser(void *ps);
```

Frees the parser state allocated by `stream_grammar_new_parser`. Must be safe to call with `NULL`.

```c
void stream_grammar_delete_parser(void *ps) {
    if (ps) monpstate_delete((monpstate *)ps);
}
```

---

### `stream_grammar_create_ctx`

```c
void *stream_grammar_create_ctx(void);
```

Allocates and zero-initialises the per-subject context struct (`MonCtx`, `TxCtx`, `PipCtx`, etc.). This struct serves as the side channel through which grammar actions communicate completed attribute values to the plugin after `push_parse` returns.

```c
void *stream_grammar_create_ctx(void) {
    return calloc(1, sizeof(MonCtx));
}
```

The context must be zero-initialised (`calloc`, not `malloc`) because grammar actions accumulate into it incrementally — a partially-constructed context must not have garbage values.

---

### `stream_grammar_destroy_ctx`

```c
void stream_grammar_destroy_ctx(void *ctx);
```

Frees the context. Called when a subject's session is torn down (via `stream_session_destroy`).

```c
void stream_grammar_destroy_ctx(void *ctx) {
    free(ctx);
}
```

---

### `stream_grammar_create_aggregate`

```c
void *stream_grammar_create_aggregate(void);
```

Allocates and zero-initialises the session-wide aggregate struct (`LogStats`, `TxStats`, `PipelineStats`). One aggregate exists per `MultiSession` (i.e., per `stream_session_create` call). It accumulates results from all completed phrases.

```c
void *stream_grammar_create_aggregate(void) {
    return calloc(1, sizeof(LogStats));
}
```

---

### `stream_grammar_destroy_aggregate`

```c
void stream_grammar_destroy_aggregate(void *agg);
```

Frees the aggregate. Called from `stream_session_destroy`.

---

### `stream_grammar_push_event`

```c
int stream_grammar_push_event(void       *ps,
                               const char *event_name,
                               const char *subject_id,
                               int64_t     timestamp_ms,
                               void       *ctx);
```

The most complex function in the interface. Translates an event name string to a Bison token, constructs the semantic value, invokes the push parser, and returns a status code.

**Return values** (from `stream_monitor_api.h`):

| Value | Meaning |
|---|---|
| `STREAM_PUSH_SNAPSHOT` (3) | Phrase completed; call `merge_result` then `get_snapshot_json` |
| `STREAM_PUSH_MORE` (2) | Valid prefix; push next event |
| `STREAM_PUSH_REJECT` (1) | Invalid event sequence; subject is dead |

**Canonical implementation structure:**

```c
int stream_grammar_push_event(void       *ps,
                               const char *event_name,
                               const char *subject_id,
                               int64_t     timestamp_ms,
                               void       *ctx)
{
    // 1. Resolve event name to Bison token integer
    int token = event_name_to_token(event_name);
    if (token < 0) return STREAM_PUSH_REJECT;

    // 2. Construct semantic value (fills EventData-equivalent struct)
    MONSTYPE val;
    memset(&val, 0, sizeof(val));
    strncpy(val.event.order_id, subject_id, sizeof(val.event.order_id) - 1);
    val.event.ts = (long long)timestamp_ms;

    // 3. Zero-initialise location (not used for semantic purposes)
    MONLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    // 4. Register speculative prefix callback and reset flag
    MonCtx *mctx = (MonCtx *)ctx;
    monpstate_set_prefix_callback((monpstate *)ps, on_valid_prefix);
    g_snapshot_updated    = 0;
    mctx->suppress_output = 1;   // silence monerror during clone reductions

    // 5. Push token to live parser
    int rc = monpush_parse((monpstate *)ps, token, &val, &loc, ctx);

    // 6. Re-enable error output
    mctx->suppress_output = 0;

    // 7. Translate result
    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}
```

**Why `suppress_output = 1`?**

When `yy_check_valid_prefix` runs the clone to test for phrase completion on non-final tokens, the clone will hit a syntax error (EOF is not acceptable). Standard Bison calls `yyerror` (here: `monerror`) on syntax errors. If the error handler printed to stderr on every speculative check that fails, the output would be flooded with spurious error messages. Setting `suppress_output = 1` in the context causes `monerror` to return immediately without printing.

**Why `g_snapshot_updated` is thread-local (`__declspec(thread)`)?**

The callback (`on_valid_prefix`) is called from inside `monpush_parse`, on the same thread as the caller. Using a thread-local flag means concurrent calls from different threads (for different subjects) never see each other's flag state. See `SPECULATIVE_PARSING.md` for the full timing analysis.

---

### `stream_grammar_merge_result`

```c
void stream_grammar_merge_result(void *agg, void *ctx);
```

Called immediately after `push_event` returns `STREAM_PUSH_SNAPSHOT`. Reads the completed phrase attributes from `ctx` and accumulates them into `agg`.

```c
void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_order_into_stats((LogStats *)agg,
                           &((MonCtx *)ctx)->latest_order);
}
```

The `latest_order` (or `latest_tx`, `latest_pipeline`) field was written by the grammar action in the start symbol's production during the live parser's default reductions — **after** `push_parse` returned, not during the speculative clone's reductions. It is therefore a fully-computed, correct value at this point.

The merge function increments counters, accumulates durations, and updates the "last seen" fields:

```c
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
```

---

### `stream_grammar_get_snapshot_json`

```c
int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz);
```

Serialises the aggregate to a null-terminated JSON string in `buf`. Returns the number of bytes written (excluding the null terminator), or `0` if `buf` is too small or the aggregate is empty.

The caller (`stream_session_get_snapshot_json` in the runtime) provides a buffer of at least `STREAM_SNAPSHOT_JSON_MAX` bytes (4096 bytes). The plugin uses `snprintf` with the provided size and checks that the entire string fit:

```c
int n = snprintf(buf, (size_t)buf_sz, "{...}", ...fields...);
return (n > 0 && n < buf_sz) ? n : 0;
```

The JSON schema is entirely defined by the plugin. The external API caller (e.g., .NET P/Invoke, `bench.c`) treats the JSON as an opaque string and does not need to know the field names.

---

### `stream_grammar_name`

```c
const char *stream_grammar_name(void);
```

Returns a static string literal naming the grammar. Used by `bench.c` for display purposes only. Not called by `stream_monitor.c`.

```c
const char *stream_grammar_name(void) {
    return "order";   // or "tx", "pipeline", etc.
}
```

---

### `stream_grammar_bench_events`

```c
const char **stream_grammar_bench_events(void);
```

Returns a null-terminated array of event name strings representing the grammar's **nominal happy-path sequence** (the shortest complete phrase that ends in a successful outcome). Used by `bench.c` to drive synthetic benchmark load.

```c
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
```

The array must be `static` (its lifetime must exceed the function call). The caller must not free it.

---

## Complete Plugin Tutorial

This section walks through writing a complete plugin from scratch for a new domain: an **IoT sensor session** grammar.

### Step 1: Design the Grammar

Before writing code, design the grammar to satisfy the constraints:
1. Each flow ends with a unique terminal not shared by any other flow or intermediate state.
2. No strict prefix of a complete phrase is itself a complete phrase.

**Domain:** IoT sensor lifecycle. A sensor comes online, optionally emits an alert, and goes offline.

**Proposed grammar:**
```
session
    : SENSOR_ONLINE NORMAL_OFFLINE       /* normal: online, no events, offline */
    | SENSOR_ONLINE ALERT_DETECTED ALERT_OFFLINE  /* alert: online, alert, offline */
    | SENSOR_ONLINE FAULT_DETECTED       /* fault: online, then hardware fault */
```

- After `SENSOR_ONLINE`: next `ALERT_DETECTED` → alert path; `FAULT_DETECTED` → fault path; `NORMAL_OFFLINE` → normal path.
- No ambiguity; no intermediate accepting prefix.
- `NORMAL_OFFLINE` vs `ALERT_OFFLINE` are different tokens — so the alert path needs `ALERT_OFFLINE` not the shared `NORMAL_OFFLINE` used by the normal path.

### Step 2: Write the Grammar File (`grammar/iot.y`)

```bison
%code requires {

typedef struct IotStats {
    int total_sessions;
    int normal;
    int alert;
    int fault;
    int sla_breaches;
    long long total_duration_ms;
    char last_sensor_id[64];
    char last_status[32];
} IotStats;

typedef struct IotAttrs {
    char      sensor_id[64];
    long long start_ts;
    long long end_ts;
    int       normal;
    int       alert;
    int       fault;
    char      final_status[32];
    double    duration_seconds;
    int       sla_breached;   /* SLA: 3600 s = 1 hour */
} IotAttrs;

typedef struct IotEventData {
    char      sensor_id[64];
    long long ts;
} IotEventData;

typedef struct IotCtx {
    int      suppress_output;
    IotAttrs latest_session;
} IotCtx;

typedef struct IOTLTYPE IOTLTYPE;
void ioterror(IOTLTYPE *locp, void *ctx, const char *msg);

} /* end %code requires */

%code {
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void init_iot_attrs(IotAttrs *a) {
    memset(a, 0, sizeof(*a));
    strcpy(a->final_status, "RUNNING");
}

static void finalize_session(IotAttrs *a) {
    if (a->start_ts > 0 && a->end_ts > 0) {
        a->duration_seconds = (double)(a->end_ts - a->start_ts) / 1000.0;
        a->sla_breached     = (a->duration_seconds > 3600.0) ? 1 : 0;
    }
}

void ioterror(IOTLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((IotCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "iot parse error: %s\n", msg);
}
} /* end %code */

%define api.pure   full
%define api.push-pull push
%define api.prefix {iot}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

%union {
    IotEventData event;
    IotAttrs     session;
}

%token <event> SENSOR_ONLINE
%token <event> NORMAL_OFFLINE
%token <event> ALERT_DETECTED
%token <event> ALERT_OFFLINE
%token <event> FAULT_DETECTED

%type <session> session
%type <session> normal_flow
%type <session> alert_flow
%type <session> fault_flow

%start session

%%

session
    : SENSOR_ONLINE normal_flow
      { $$ = $2; strncpy($$.sensor_id, $1.sensor_id, sizeof($$.sensor_id)-1);
        $$.start_ts = $1.ts; finalize_session(&$$);
        if (ctx) ((IotCtx *)ctx)->latest_session = $$; }
    | SENSOR_ONLINE alert_flow
      { $$ = $2; strncpy($$.sensor_id, $1.sensor_id, sizeof($$.sensor_id)-1);
        $$.start_ts = $1.ts; finalize_session(&$$);
        if (ctx) ((IotCtx *)ctx)->latest_session = $$; }
    | SENSOR_ONLINE fault_flow
      { $$ = $2; strncpy($$.sensor_id, $1.sensor_id, sizeof($$.sensor_id)-1);
        $$.start_ts = $1.ts; finalize_session(&$$);
        if (ctx) ((IotCtx *)ctx)->latest_session = $$; }
    ;

normal_flow
    : NORMAL_OFFLINE
      { init_iot_attrs(&$$); $$.end_ts = $1.ts;
        $$.normal = 1; strcpy($$.final_status, "OFFLINE"); }
    ;

alert_flow
    : ALERT_DETECTED ALERT_OFFLINE
      { init_iot_attrs(&$$); $$.end_ts = $2.ts;
        $$.alert = 1; strcpy($$.final_status, "ALERT_OFFLINE"); }
    ;

fault_flow
    : FAULT_DETECTED
      { init_iot_attrs(&$$); $$.end_ts = $1.ts;
        $$.fault = 1; strcpy($$.final_status, "FAULT"); }
    ;

%%
```

### Step 3: Run Bison

```bash
wsl bison -d -o generated/iot.tab.c grammar/iot.y
```

This produces:
- `generated/iot.tab.c` — the parser implementation
- `generated/iot.tab.h` — token values, type definitions, parser API

Verify the generated API names:
```bash
grep "iotpstate\|iotpush_parse\|iotpstate_set_prefix" generated/iot.tab.h
```

Expected output:
```
typedef struct iotpstate iotpstate;
int iotpush_parse(iotpstate *ps, ...);
typedef int (*iotprefix_callback)(iotpstate *ps, iotpstate *completed, IOTSTYPE const *result);
void iotpstate_set_prefix_callback(iotpstate *ps, iotprefix_callback cb);
```

### Step 4: Write the Plugin (`src/iot_plugin.c`)

```c
#include "../include/stream_grammar.h"
#include "../generated/iot.tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Token lookup */
static int event_name_to_token(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "SENSOR_ONLINE")   == 0) return SENSOR_ONLINE;
    if (strcmp(name, "NORMAL_OFFLINE")  == 0) return NORMAL_OFFLINE;
    if (strcmp(name, "ALERT_DETECTED")  == 0) return ALERT_DETECTED;
    if (strcmp(name, "ALERT_OFFLINE")   == 0) return ALERT_OFFLINE;
    if (strcmp(name, "FAULT_DETECTED")  == 0) return FAULT_DETECTED;
    return -1;
}

/* Aggregate accumulation */
static void merge_iot_into_stats(IotStats *s, const IotAttrs *a) {
    s->total_sessions++;
    if (a->normal) s->normal++;
    if (a->alert)  s->alert++;
    if (a->fault)  s->fault++;
    s->total_duration_ms += (long long)(a->duration_seconds * 1000.0);
    if (a->sla_breached) s->sla_breaches++;
    strncpy(s->last_sensor_id, a->sensor_id,    sizeof(s->last_sensor_id) - 1);
    strncpy(s->last_status,    a->final_status, sizeof(s->last_status)    - 1);
}

/* Thread-local snapshot flag */
static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(iotpstate *ps, iotpstate *completed, IOTSTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}

/* stream_grammar_* implementations */

void *stream_grammar_new_parser(void)            { return iotpstate_new(); }
void  stream_grammar_delete_parser(void *ps)     { if (ps) iotpstate_delete((iotpstate *)ps); }
void *stream_grammar_create_ctx(void)            { return calloc(1, sizeof(IotCtx)); }
void  stream_grammar_destroy_ctx(void *ctx)      { free(ctx); }
void *stream_grammar_create_aggregate(void)      { return calloc(1, sizeof(IotStats)); }
void  stream_grammar_destroy_aggregate(void *a)  { free(a); }

int stream_grammar_push_event(void *ps, const char *event_name,
                               const char *subject_id, int64_t timestamp_ms, void *ctx)
{
    int token = event_name_to_token(event_name);
    if (token < 0) return STREAM_PUSH_REJECT;

    IOTSTYPE val;
    memset(&val, 0, sizeof(val));
    strncpy(val.event.sensor_id, subject_id, sizeof(val.event.sensor_id) - 1);
    val.event.ts = (long long)timestamp_ms;

    IOTLTYPE loc;
    memset(&loc, 0, sizeof(loc));

    IotCtx *ictx = (IotCtx *)ctx;
    iotpstate_set_prefix_callback((iotpstate *)ps, on_valid_prefix);
    g_snapshot_updated    = 0;
    ictx->suppress_output = 1;

    int rc = iotpush_parse((iotpstate *)ps, token, &val, &loc, ctx);

    ictx->suppress_output = 0;

    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}

void stream_grammar_merge_result(void *agg, void *ctx) {
    merge_iot_into_stats((IotStats *)agg, &((IotCtx *)ctx)->latest_session);
}

int stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz) {
    const IotStats *s = (const IotStats *)agg;
    if (!s || !buf || buf_sz <= 0) return 0;
    int n = snprintf(buf, (size_t)buf_sz,
        "{"
        "\"totalSessions\":%d,"
        "\"normal\":%d,"
        "\"alert\":%d,"
        "\"fault\":%d,"
        "\"slaBreaches\":%d,"
        "\"totalDurationMs\":%lld,"
        "\"lastSensorId\":\"%s\","
        "\"lastStatus\":\"%s\""
        "}",
        s->total_sessions, s->normal, s->alert, s->fault,
        s->sla_breaches, s->total_duration_ms,
        s->last_sensor_id, s->last_status);
    return (n > 0 && n < buf_sz) ? n : 0;
}

const char *stream_grammar_name(void) { return "iot"; }

const char **stream_grammar_bench_events(void) {
    static const char *events[] = {
        "SENSOR_ONLINE", "NORMAL_OFFLINE", NULL
    };
    return events;
}
```

### Step 5: Add to Build Script

In the PowerShell build script (`C:\tmp\runbuild.ps1`), add:

```powershell
# Generate IoT grammar
& wsl bison -d -o generated/iot.tab.c grammar/iot.y

# Build IoT benchmark
New-Item -ItemType Directory -Force build\bi | Out-Null
Compile bench_iot @(
    '/nologo', '/MD', '/W3', '/DSTREAM_MONITOR_STATIC',
    'src\bench.c', 'src\stream_monitor.c', 'src\iot_plugin.c', 'generated\iot.tab.c',
    '/I', 'generated', '/I', 'include',
    '/Fe:build\bench_iot.exe', '/Fo:build\bi\'
)
```

In `build.bat`, add:
```batch
echo --- Running Bison: iot grammar ---
wsl bison -d -o generated/iot.tab.c grammar/iot.y
if errorlevel 1 ( echo Bison [iot] failed & exit /b 1 )

echo --- Building bench_iot.exe ---
if not exist build\bi mkdir build\bi
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\bench.c src\stream_monitor.c src\iot_plugin.c generated\iot.tab.c ^
   /I generated /I include ^
   /Fe:build\bench_iot.exe ^
   /Fo:build\bi\
if errorlevel 1 ( echo bench_iot build failed & exit /b 1 )
```

### Step 6: Test

```powershell
# Build
powershell -ExecutionPolicy Bypass -File C:\tmp\runbuild.ps1

# Run benchmark
.\build\bench_iot.exe

# Add to comparison script (scripts\run_bench.ps1 exes array):
# [pscustomobject]@{ Name = "iot"; Exe = "build\bench_iot.exe" }
```

---

## Common Mistakes and How to Avoid Them

### Reading Attributes Inside the Callback

```c
// WRONG: do not read ctx->latest_order here
static int on_valid_prefix(monpstate *ps, monpstate *completed, MONSTYPE const *result) {
    OrderAttrs *attrs = &result->order;  // WRONG: clone has inconsistent stacks
    capture_snapshot(attrs);
    return 0;
}
```

The clone's stacks are inconsistent at callback time. Only set the flag; read attributes after `push_parse` returns. See `SPECULATIVE_PARSING.md` §4.

### Wrong Parser State Type Name

With prefix `pip`, the type is `pippstate` (double `p`), not `pipstate`.

```c
// WRONG
return pipstate_new();

// CORRECT
return pippstate_new();
```

Check the generated header: `grep "typedef struct" generated/pipeline.tab.h`.

### Forgetting `suppress_output`

Without suppressing error output, every speculative check that fails on a non-final token will call `monerror` (or the grammar's error function), flooding stderr with spurious error messages during normal operation.

```c
mctx->suppress_output = 1;
int rc = monpush_parse(...);
mctx->suppress_output = 0;
```

The error function must honour the flag:
```c
void monerror(MONLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((MonCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "order parse error: %s\n", msg);
}
```

### Spurious Intermediate Accepting Prefix

If two flows share a prefix that is itself a complete phrase under a different production, the speculative check will fire prematurely. The subject is marked `completed=1` and all subsequent events for that subject are ignored.

Design each flow so its final token appears only at the end of that specific flow.

### Missing `NULL` Terminator in `bench_events`

The array returned by `stream_grammar_bench_events` must end with `NULL`:
```c
static const char *events[] = {
    "SENSOR_ONLINE", "NORMAL_OFFLINE",
    NULL    // required: bench.c iterates until NULL
};
```

### Not Zero-Initialising the Context

Grammar actions may read the context before writing it (e.g., `if (a->created_ts > 0)`). Using `malloc` instead of `calloc` for the context will cause spurious non-zero values to be read:
```c
// WRONG
return malloc(sizeof(MonCtx));

// CORRECT
return calloc(1, sizeof(MonCtx));
```
