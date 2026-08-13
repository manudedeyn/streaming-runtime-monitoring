# Streaming Runtime Monitor: System Design and Implementation

**Proof-of-concept for: Incremental Attribute Grammar Evaluation for Streaming Runtime Monitoring**

---

## Table of Contents

1. [System Overview](#1-system-overview)
2. [Theoretical Foundation](#2-theoretical-foundation)
3. [Repository Structure](#3-repository-structure)
4. [Layer 1 — The Grammar and Attribute Definitions](#4-layer-1--the-grammar-and-attribute-definitions)
5. [Layer 2 — The Custom Bison Skeleton and Speculative Parsing](#5-layer-2--the-custom-bison-skeleton-and-speculative-parsing)
6. [Layer 3 — The C DLL and Streaming Session](#6-layer-3--the-c-dll-and-streaming-session)
7. [Layer 4 — The Generic ABI Contract](#7-layer-4--the-generic-abi-contract)
8. [Layer 5 — The .NET Azure Functions Host](#8-layer-5--the-net-azure-functions-host)
9. [Layer 6 — Azure Infrastructure](#9-layer-6--azure-infrastructure)
10. [End-to-End Data Flow](#10-end-to-end-data-flow)
11. [The Snapshot Timing Problem and Its Solution](#11-the-snapshot-timing-problem-and-its-solution)
12. [The BackgroundService Session Model](#12-the-backgroundservice-session-model)
13. [Per-Subject Parser Sessions and True Concurrency](#13-per-subject-parser-sessions-and-true-concurrency)
14. [Grammar Pluggability](#14-grammar-pluggability)
15. [Build System](#15-build-system)
16. [Running the Demo](#16-running-the-demo)
17. [Verified Output](#17-verified-output)

---

## 1. System Overview

This system is a proof-of-concept for *incremental attribute grammar evaluation* applied to *streaming runtime monitoring*. The core research question it answers is:

> Can attribute grammars be evaluated *incrementally and continuously* over an unbounded stream of events, without waiting for the stream to terminate, while still computing fully-reduced synthesised attributes after each complete phrase?

The answer demonstrated here is **yes**, achieved through a combination of:

- A **custom GNU Bison build** (v3.8.2.64-8034-modified) that extends the standard push-parser skeleton with speculative parsing support.
- A **streaming session DLL** that wraps the push parser and exposes a generic four-function C API.
- A **per-subject session map** inside the DLL: each monitored subject (e.g., each order) gets its own independent LALR push-parser instance, so events from different subjects can arrive in any interleaved order without conflicting in the state machine.
- An **Azure Functions BackgroundService** that holds a live DLL session for the process lifetime, processing events in O(1) per token with no replay.
- **Azure Event Hubs** as the real-time event ingestion layer.

The system processes an order-log grammar as its concrete domain, computing aggregate KPIs (total phrases, completion counts, SLA violations, cumulative duration) incrementally as each order-lifecycle event arrives from any number of concurrent sources.

---

## 2. Theoretical Foundation

### Attribute Grammars

An attribute grammar augments a context-free grammar (CFG) with *attributes* associated with grammar symbols, and *semantic rules* that define how attribute values are computed from the values of other attributes. Two kinds of attributes exist:

- **Synthesised attributes**: computed bottom-up — a nonterminal's attribute value is derived from the attribute values of its children in the parse tree.
- **Inherited attributes**: computed top-down — passed from a parent node to its children.

This implementation uses **synthesised attributes exclusively**. Every value in the grammar flows strictly upward from terminal tokens through sub-productions to the start symbol.

### The Streaming Problem

Standard attribute grammar evaluators assume a complete parse tree is available before evaluation begins. For a streaming setting where the input is an unbounded sequence of events, this assumption fails: the stream never terminates, so the parse tree is never complete.

The standard solution — push a synthetic EOF token whenever a query is needed — disrupts the live parser's state and cannot be used for continuous monitoring.

### Valid Prefix Detection

The key insight enabling the streaming approach is *valid prefix detection*. A string `w` is a *valid prefix* of a language `L` if there exists some extension `w'` such that `ww' ∈ L`. After processing `n` events, if the stream so far constitutes a valid prefix that can be completed by an end-of-input marker, the parser has reached a point where all previously received events form a complete phrase — the attributes computed at that point are fully reduced and meaningful.

Rather than injecting EOF into the live parser, the system runs a *speculative clone*: a snapshot of the parser state is cloned, EOF is pushed to the clone, and if the clone accepts, the live parser is known to be at a valid phrase boundary. The clone is then discarded; the live parser continues unaffected.

### Multi-Subject Incremental Parsing

Each monitored subject (e.g., one order) produces an independent event sequence. Recognising multiple subjects concurrently requires maintaining one independent parser state per subject. The DLL manages a hash map of subject IDs to parser instances. Aggregate KPIs are accumulated by the DLL in C code after each phrase completes, rather than inside grammar actions, because the grammar's start symbol now describes a single phrase (one order), not a sequence.

---

## 3. Repository Structure

```
incremental-bison-test/
|
|-- grammar/
|   `-- mon.y                    Context-free grammar + semantic rules (attribute definitions)
|
|-- generated/
|   |-- mon.tab.c                Bison-generated LALR(1) parser (C source)
|   `-- mon.tab.h                Generated header: token values, YYSTYPE union, MonCtx
|
|-- include/
|   |-- stream_monitor_api.h     Generic 4-function ABI contract (.NET ↔ DLL)
|   `-- stream_grammar.h         Grammar plugin interface (runtime ↔ grammar plugin)
|
|-- src/
|   |-- stream_monitor.c         Generic streaming runtime (SubjectMap, session lifecycle)
|   |-- mon_plugin.c             Grammar-specific plugin (token lookup, aggregation, JSON)
|   `-- main.c                   Interactive C test driver (static link, no DLL)
|
|-- build/
|   |-- stream_monitor.dll       Compiled grammar DLL (Windows x64)
|   |-- stream_monitor.lib       Import library for static linking
|   `-- stream_test.exe          Standalone test binary
|
|-- dotnet/
|   |-- StreamMonitor.csproj     Azure Functions project (net9.0-windows, win-x64)
|   |-- Program.cs               Functions host entry point + DI registrations
|   |-- StreamParserSession.cs   P/Invoke wrapper (grammar-agnostic)
|   |-- SnapshotStore.cs         Thread-safe snapshot holder (volatile record swap)
|   |-- StreamWorkerService.cs   BackgroundService: owns live DLL session, processes channel
|   |-- StreamEventFunction.cs   HTTP triggers: POST /api/stream-event, GET /api/stream-snapshot,
|   |                              POST /api/stream-reset
|   |-- EventHubIngestFunction.cs  Event Hub trigger: routes events to BackgroundService
|   `-- Models.cs                Shared data types (StreamEventMessage)
|
|-- build.bat                    Build script (WSL bison + MSVC cl.exe)
|-- demo.ps1                     Sequential end-to-end demo (small, annotated)
|-- demo_bulk.ps1                Bulk stress test: N orders, 4 outcome profiles, milestone snapshots
`-- demo_eventhub.ps1            Concurrent live test: N parallel background jobs via Event Hub
```

---

## 4. Layer 1 — The Grammar and Attribute Definitions

**File:** `grammar/mon.y`

### 4.1 Grammar Structure

The grammar describes the lifecycle of a single order's events. The start symbol is `order` — the grammar recognises exactly **one complete order lifecycle** per parse run. This differs from the classical approach of defining a log nonterminal with left-recursive accumulation rules; accumulation across multiple orders is now performed by the DLL in C code (see Section 13).

The alphabet of eight terminal tokens:

```
ORDER_CREATED  PAYMENT_AUTHORIZED  PAYMENT_FAILED
INVENTORY_RESERVED  INVENTORY_UNAVAILABLE
SHIPMENT_CREATED  ORDER_COMPLETED  ORDER_CANCELLED
```

The production rules are:

```
order  :  ORDER_CREATED success_flow
        |  ORDER_CREATED payment_failure_flow
        |  ORDER_CREATED inventory_failure_flow

success_flow           :  PAYMENT_AUTHORIZED INVENTORY_RESERVED
                          SHIPMENT_CREATED ORDER_COMPLETED

payment_failure_flow   :  PAYMENT_FAILED ORDER_CANCELLED

inventory_failure_flow :  PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE
                          ORDER_CANCELLED
```

The start symbol is `order`. Each subject's parser runs exactly this grammar; the DLL creates one parser instance per subject and reuses the same LALR tables for all of them.

### 4.2 Semantic Value Types (the YYSTYPE union)

Three C structs carry attribute values through the grammar. They are defined in the `%code requires` block so they are emitted into both `mon.tab.c` and `mon.tab.h`:

**`EventData`** — the attribute type of every terminal token. Filled in by the DLL before each `monpush_parse` call:
```c
typedef struct EventData {
    char      order_id[64];   // subject identifier (up to 63 chars)
    long long ts;             // event timestamp, epoch milliseconds
} EventData;
```

**`OrderAttrs`** — the synthesised attribute of the `order`, `success_flow`, `payment_failure_flow`, and `inventory_failure_flow` nonterminals. Carries per-order lifecycle data:
```c
typedef struct OrderAttrs {
    char      order_id[64];
    long long created_ts;
    long long final_ts;
    int       success;
    int       payment_failure;
    int       inventory_failure;
    int       cancelled;
    char      final_status[32];
    double    duration_seconds;
    int       sla_breached;
} OrderAttrs;
```

**`LogStats`** — the aggregate KPI snapshot, accumulated by the DLL across all completed orders. Not part of the grammar union; defined in `%code requires` for shared type visibility:
```c
typedef struct LogStats {
    int       total_orders;
    int       completed_orders;
    int       cancelled_orders;
    int       payment_failures;
    int       inventory_failures;
    int       sla_breaches;
    long long total_duration_ms;
    char      last_order_id[64];
    char      last_status[32];
    double    last_duration_seconds;
    int       last_sla_breached;
} LogStats;
```

**`MonCtx`** — the parser context, passed through `%parse-param`. Contains a side-channel field `latest_order` that the grammar actions write to, making the completed `OrderAttrs` visible outside the parser without requiring access to the internal value stack:
```c
typedef struct MonCtx {
    int        suppress_output;  // suppress monerror during speculative cloning
    OrderAttrs latest_order;     // written by every order-rule action
} MonCtx;
```

### 4.3 Semantic Rules (Attribute Equations)

**Terminal tokens** carry `EventData` via `%token <event>`. Their values are set by the DLL before each parser call — no semantic rule is needed.

**`success_flow`** — collects the final timestamp and sets the outcome flags:
```c
success_flow : PAYMENT_AUTHORIZED INVENTORY_RESERVED SHIPMENT_CREATED ORDER_COMPLETED
  {
      init_order_attrs(&$$);
      $$.final_ts = $4.ts;
      $$.success  = 1;
      strcpy($$.final_status, "COMPLETED");
  }
```

**`payment_failure_flow`** and **`inventory_failure_flow`** are analogous, setting their respective outcome flags.

**`order`** — completes the per-order attribute by combining the `ORDER_CREATED` token's data with the sub-production's partial result, then calling `finalize_order` to compute derived attributes, and writing the result to `ctx->latest_order`:
```c
order : ORDER_CREATED success_flow
  {
      $$ = $2;
      strncpy($$.order_id, $1.order_id, sizeof($$.order_id) - 1);
      $$.created_ts = $1.ts;
      finalize_order(&$$);
      if (ctx) ((MonCtx *)ctx)->latest_order = $$;
  }
```

`finalize_order` computes two derived synthesised attributes:
```c
static void finalize_order(OrderAttrs *a) {
    if (a->created_ts > 0 && a->final_ts > 0) {
        a->duration_seconds = (double)(a->final_ts - a->created_ts) / 1000.0;
        a->sla_breached     = (a->duration_seconds > 120.0) ? 1 : 0;
    }
}
```

The SLA threshold is 120 seconds. The write to `ctx->latest_order` is the critical side channel: it makes the completed `OrderAttrs` available to the DLL after `monpush_parse` returns (see Section 11).

---

## 5. Layer 2 — The Custom Bison Skeleton and Speculative Parsing

**File:** `generated/mon.tab.c` (generated; the skeleton modifications are in the custom Bison build)

### 5.1 Standard Bison Push Parser Recap

GNU Bison's push-parser mode (`%define api.push-pull push`) exposes an incremental interface: rather than reading tokens internally, the caller pushes one token at a time by calling `yypush_parse(ps, token, &lval, &lloc, ctx)`. The parser maintains its LALR(1) state across calls in a heap-allocated `yypstate` object. The return code is:

- `0` — accepted (start symbol reduced, parse complete)
- `1` — syntax error (unrecoverable)
- `YYPUSH_MORE` (= 4 in this build) — more tokens needed

For a streaming monitor the parser lives in the `YYPUSH_MORE` state indefinitely — it never sees a real EOF.

### 5.2 Extensions Added by the Custom Skeleton

The custom build (v3.8.2.64-8034-modified) adds three new entry points to the generated C file:

**`yypstate_clone(yyps)`** — deep-copies a `yypstate`, duplicating the state stack, value stack, and location stack. The clone is fully independent and can be driven to completion without affecting the original.

**`yy_check_valid_prefix(yyps, ctx)`** — creates a clone, pushes a single EOF token (`token = 0`) to it, and returns the clone if it accepted, or NULL if it did not:
```c
static yypstate *
yy_check_valid_prefix(yypstate *yyps_orig, void *ctx) {
    yypstate *yyps_clone = yypstate_clone(yyps_orig);
    int yyresult = yypush_parse(yyps_clone, 0, &yylval_eof, NULL, ctx);
    if (yyresult == 0)
        return yyps_clone;   // valid prefix: clone accepted
    yypstate_delete(yyps_clone);
    return NULL;
}
```

**`yypstate_set_prefix_callback(yyps, cb)`** — registers a callback of type:
```c
typedef int (*yyprefix_callback_t)(yypstate *live,
                                   yypstate *completed,
                                   YYSTYPE const *result);
```

### 5.3 Where the Check Is Injected

Inside the generated `yypush_parse` function, the speculative check is inserted **after the shift** — after `*++yyvsp = yylval` (value stack push) and after `yychar = YYMPTY` (lookahead cleared), but **before** `goto yynewstate` (which performs `*++yyssp = yystate`, the state stack push):

```c
/* Shift the lookahead token. */
yystate = yyn;
*++yyvsp = yylval;     // value stack: N items
*++yylsp = yylloc;
yychar = YYEMPTY;

/* Check for valid prefix after shift. */        // <-- INSERTED
if (yyps->yyprefix_callback) {
    yypstate *completed = yy_check_valid_prefix(yyps, ctx);
    if (completed) {
        int r = yyps->yyprefix_callback(yyps, completed,
                    yy_pstate_value_stack_top(completed));
        yypstate_delete(completed);
        if (r != 0) YYABORT;
    }
}

goto yynewstate;  // state stack: *++yyssp = yystate (N items after this)
```

This injection point creates a subtle timing issue discussed in Section 11.

---

## 6. Layer 3 — The C DLL and Streaming Session

**Files:** `src/stream_monitor.c`, `src/mon_plugin.c`, `include/stream_grammar.h`

### 6.1 Architecture Overview

The DLL is split into two parts with a clean internal interface:

- **`stream_monitor.c`** — the *generic runtime*. Knows nothing about the grammar, token names, or attribute types. Owns the `SubjectMap`, session lifecycle, and the `stream_monitor_api.h` exports. Calls the plugin via `stream_grammar_*` function pointers.
- **`mon_plugin.c`** — the *grammar plugin*. Contains all order-grammar-specific code: token name lookup, `MonCtx`/`LogStats`/`monpstate` lifecycle, the speculative callback, attribute merging, and JSON serialisation.

To adapt the DLL to a different grammar, `mon_plugin.c` is replaced. `stream_monitor.c` is never modified.

### 6.2 The Grammar Plugin Interface (`stream_grammar.h`)

Nine functions form the contract between the generic runtime and the grammar plugin. All parser/context/aggregate handles are opaque `void *` owned by the plugin:

```c
// Parser-instance lifecycle
void *stream_grammar_new_parser(void);
void  stream_grammar_delete_parser(void *ps);

// Per-subject context lifecycle
void *stream_grammar_create_ctx(void);
void  stream_grammar_destroy_ctx(void *ctx);

// Session-wide aggregate lifecycle
void *stream_grammar_create_aggregate(void);
void  stream_grammar_destroy_aggregate(void *agg);

// Feed one event; returns STREAM_PUSH_SNAPSHOT / MORE / REJECT
int   stream_grammar_push_event(void *ps, const char *event_name,
                                const char *subject_id, int64_t ts, void *ctx);

// Merge completed phrase into aggregate
void  stream_grammar_merge_result(void *agg, void *ctx);

// Serialise aggregate to JSON
int   stream_grammar_get_snapshot_json(void *agg, char *buf, int buf_sz);
```

### 6.3 Data Structures (`stream_monitor.c`)

`SubjectSession` now holds opaque handles rather than grammar-specific types:

```c
typedef struct SubjectSession {
    char  subject_id[64];
    void *ps;           // opaque parser state (grammar-owned)
    void *ctx;          // opaque per-subject context (grammar-owned)
    int   completed;    // 1 once the phrase has been recognised
    int   dead;         // 1 after a parse error for this subject
} SubjectSession;

typedef struct MultiSession {
    SubjectMap subjects;
    void      *aggregate;   // opaque session-wide accumulator (grammar-owned)
    int        has_snapshot;
} MultiSession;
```

### 6.4 Subject Session Lookup

`map_get_or_create` uses djb2 hashing with linear probing (256-slot power-of-two table). On the first encounter of a `subjectId`, it allocates a `SubjectSession` and calls the plugin to create the parser and context:

```c
ss->ps  = stream_grammar_new_parser();
ss->ctx = stream_grammar_create_ctx();
```

### 6.5 The Push Function

`stream_session_push_named` in `stream_monitor.c` is now fully generic:

1. Looks up (or creates) the `SubjectSession` for the given `subject_id`.
2. Skips events for subjects that have already completed or errored.
3. Calls `stream_grammar_push_event(ss->ps, event_name, subject_id, ts, ss->ctx)`.
4. On `STREAM_PUSH_SNAPSHOT`: calls `stream_grammar_merge_result(ms->aggregate, ss->ctx)`, marks subject completed.
5. On `STREAM_PUSH_REJECT`: marks subject dead.
6. Returns the result code.

### 6.6 Grammar Plugin (`mon_plugin.c`)

`stream_grammar_push_event` contains all grammar-specific logic:

1. Resolves the event name string to a Bison token integer via `event_name_to_type` + `event_to_token`.
2. Constructs a `MONSTYPE` semantic value with the subject ID and timestamp.
3. Registers the speculative callback and sets a thread-local flag `g_snapshot_updated`.
4. Calls `monpush_parse`.
5. After return: returns `STREAM_PUSH_SNAPSHOT` if `g_snapshot_updated` was set, `STREAM_PUSH_REJECT` if `rc == 1`, else `STREAM_PUSH_MORE`.

The thread-local flag replaces the former `SubjectSession.snapshot_updated` field — since the plugin now owns the context, the flag is a plugin-internal detail:

```c
static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(monpstate *ps, monpstate *completed, MONSTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;
    return 0;
}
```

`stream_grammar_merge_result` accumulates `OrderAttrs` into `LogStats`. `stream_grammar_get_snapshot_json` serialises `LogStats` to JSON. Both functions know `MonCtx` and `LogStats` by name — this is the only place in the entire codebase where those types appear outside the grammar file.

### 6.7 JSON Serialisation

The plugin serialises the aggregate `LogStats` to a JSON string on each phrase completion. The .NET layer treats this as an opaque blob and embeds it unchanged in the HTTP response.

---

## 7. Layer 4 — The Generic ABI Contracts

**Files:** `include/stream_monitor_api.h`, `include/stream_grammar.h`

The system has two distinct ABI layers, each with a different purpose:

**`stream_monitor_api.h`** — the *external* contract between the DLL and the .NET host. Four functions. Never changes regardless of grammar.

**`stream_grammar.h`** — the *internal* contract between the generic C runtime (`stream_monitor.c`) and the grammar plugin (`mon_plugin.c`). Nine functions. Also never changes; only the implementing file changes with the grammar.

Together they create a two-level plugin architecture: the .NET layer is insulated from all C details by `stream_monitor_api.h`, and the C runtime layer is insulated from all grammar details by `stream_grammar.h`.

`stream_monitor_api.h` defines the four-function interface exposed by the DLL. It is the sole contract between the grammar layer (C) and the monitoring layer (.NET). To replace the order-log grammar with any other grammar, only the DLL needs to change — the Azure Functions host, the P/Invoke wrapper, the BackgroundService, and the Event Hub bindings all remain untouched.

```c
// Create/destroy a session (wraps monpstate lifecycle + SubjectMap)
void *stream_session_create(void);
void  stream_session_destroy(void *session);

// Push one event by canonical string name
int   stream_session_push_named(void       *session,
                                const char *event_name,
                                const char *subject_id,
                                int64_t     timestamp_ms);

// Retrieve computed attributes as a JSON string
int   stream_session_get_snapshot_json(void *session,
                                       char *buf,
                                       int   buf_sz);
```

Return codes from `stream_session_push_named`:
| Code | Value | Meaning |
|---|---|---|
| `STREAM_PUSH_REJECT` | 1 | Invalid event sequence for this subject; subject is dead |
| `STREAM_PUSH_MORE` | 2 | Valid prefix; send more events |
| `STREAM_PUSH_SNAPSHOT` | 3 | Phrase completed; aggregate attributes are ready |

The API uses `__declspec(dllexport/dllimport)` macros controlled by `STREAM_MONITOR_EXPORTS` (DLL build) and `STREAM_MONITOR_STATIC` (static test build).

---

## 8. Layer 5 — The .NET Azure Functions Host

**Directory:** `dotnet/`

The .NET project targets `net9.0-windows` with `RuntimeIdentifier = win-x64` (required because `stream_monitor.dll` is a Windows x64 native binary). It uses the Azure Functions Isolated Worker model, which supports `IHostedService`/`BackgroundService`.

### 8.1 P/Invoke Wrapper (`StreamParserSession.cs`)

`StreamParserSession` is a `sealed` C# class wrapping the four native DLL functions via Platform Invocation Services (P/Invoke):

```csharp
[DllImport("stream_monitor", CallingConvention = CallingConvention.Cdecl)]
private static extern IntPtr stream_session_create();

[DllImport("stream_monitor", CallingConvention = CallingConvention.Cdecl,
           CharSet = CharSet.Ansi, BestFitMapping = false)]
private static extern int stream_session_push_named(
    IntPtr session,
    [MarshalAs(UnmanagedType.LPStr)] string eventName,
    [MarshalAs(UnmanagedType.LPStr)] string subjectId,
    long   timestampMs);

[DllImport("stream_monitor", CallingConvention = CallingConvention.Cdecl)]
private static extern int stream_session_get_snapshot_json(
    IntPtr session,
    [Out, MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 2)] byte[] buf,
    int    bufSz);
```

The class implements `IDisposable` and calls `stream_session_destroy` in `Dispose()`. Its two public methods are:

```csharp
public StreamPushResult PushNamed(string eventName, string subjectId, long timestampMs);
public string? GetSnapshotJson();   // returns null if no phrase has completed yet
```

### 8.2 Data Model (`Models.cs`)

A single type constitutes the data model:

**`StreamEventMessage`** — the inbound event payload, grammar-agnostic:
```csharp
public record StreamEventMessage(
    string SubjectId,    // identifier of the monitored entity
    string EventType,    // canonical event name, resolved by the DLL
    long   TimestampMs   // epoch milliseconds
);
```

There is no persistent event log and no replay state — the DLL session is kept alive for the process lifetime (see Section 12).

### 8.3 Snapshot Store (`SnapshotStore.cs`)

`SnapshotStore` holds the most recent snapshot in a `volatile` reference field, enabling lock-free reads from any HTTP function thread:

```csharp
public sealed class SnapshotStore {
    private volatile SnapshotState _current = new(null, 0, 0);
    public SnapshotState Current => _current;

    public void Update(string json, int completions, int eventsReceived)
        => _current = new SnapshotState(json, completions, eventsReceived);

    public void Reset() => _current = new SnapshotState(null, 0, 0);
}

public record SnapshotState(string? Json, int Completions, int EventsReceived);
```

The volatile record swap is safe because `SnapshotState` is immutable: readers always see either the old or the new complete record, never a partially-written one.

### 8.4 BackgroundService (`StreamWorkerService.cs`)

`StreamWorkerService` is a `BackgroundService` registered as a singleton hosted service. It owns a single `StreamParserSession` for the lifetime of the process and processes events from an unbounded `Channel<StreamEventMessage?>`:

```csharp
public sealed class StreamWorkerService : BackgroundService {
    private readonly Channel<StreamEventMessage?> _queue;
    private readonly SnapshotStore _store;

    public void Enqueue(StreamEventMessage msg) => _queue.Writer.TryWrite(msg);
    public void Reset()                         => _queue.Writer.TryWrite(null);

    protected override async Task ExecuteAsync(CancellationToken stoppingToken) {
        var session = new StreamParserSession();
        bool dead = false;
        int completions = 0, eventsReceived = 0;

        await foreach (var msg in _queue.Reader.ReadAllAsync(stoppingToken)) {
            if (msg is null) {
                // null = reset sentinel: discard session, start fresh
                session.Dispose();
                session = new StreamParserSession();
                dead = false; completions = 0; eventsReceived = 0;
                _store.Reset();
                continue;
            }
            if (dead) continue;

            eventsReceived++;
            var result = session.PushNamed(msg.EventType, msg.SubjectId, msg.TimestampMs);

            if (result == StreamPushResult.Snapshot) {
                completions++;
                var json = session.GetSnapshotJson();
                if (json != null) _store.Update(json, completions, eventsReceived);
            } else if (result == StreamPushResult.Reject) {
                dead = true;
            }
        }
        session.Dispose();
    }
}
```

Key properties:
- **O(1) per event**: no event log, no replay. Each token is pushed once and immediately processed.
- **Single reader**: the channel is created with `SingleReader = true`, allowing the reader loop to skip lock acquisition.
- **Reset via null sentinel**: sending `null` into the channel causes the worker to dispose and recreate the session atomically within the single-reader loop, avoiding races.
- **`dead` flag**: once a subject causes a grammar reject, subsequent events for that subject are discarded at the DLL level (per-subject session map). The top-level `dead` flag in the worker is a session-level safety net.

### 8.5 Dependency Injection (`Program.cs`)

```csharp
services.AddSingleton<SnapshotStore>();
services.AddSingleton<StreamWorkerService>();
services.AddHostedService(sp => sp.GetRequiredService<StreamWorkerService>());
```

Registering `StreamWorkerService` both as a singleton and as a hosted service allows HTTP functions to inject it by type and call `Enqueue`/`Reset` directly.

### 8.6 HTTP Functions (`StreamEventFunction.cs`)

Three HTTP-triggered functions:

**`POST /api/stream-event`** — accepts a `StreamEventMessage` JSON body, calls `_worker.Enqueue(ev)`, and returns HTTP 202 immediately. The processing is asynchronous via the channel.

**`GET /api/stream-snapshot`** — reads `_store.Current` (lock-free volatile read) and returns the current snapshot. The `Json` string from the DLL is parsed as a `JsonDocument` and embedded opaquely in the response:

```csharp
using var doc = JsonDocument.Parse(state.Json);
await response.WriteStringAsync(JsonSerializer.Serialize(new {
    completionsRecognised = state.Completions,
    eventsReceived        = state.EventsReceived,
    snapshot              = doc.RootElement   // opaque, schema defined by DLL
}, JsonOpts));
```

**`POST /api/stream-reset`** — calls `_worker.Reset()`, which enqueues a null sentinel, and returns HTTP 202 `{"status":"RESET_QUEUED"}`.

### 8.7 Event Hub Trigger (`EventHubIngestFunction.cs`)

```csharp
[Function("IngestEventHub")]
public async Task Run(
    [EventHubTrigger("stream-events",
        Connection = "EventHubConnection",
        ConsumerGroup = "$Default")]
    string[] events,
    FunctionContext context)
```

Each message in the batch is deserialised as a `StreamEventMessage` and enqueued into the `StreamWorkerService`. The Event Hub path and the HTTP path are functionally identical from the worker's perspective — both call `_worker.Enqueue(msg)`.

---

## 9. Layer 6 — Azure Infrastructure

| Resource | Name | SKU/Tier |
|---|---|---|
| Resource Group | `rg-orderparser` | -- |
| Storage Account | `orderparserstore` | Standard LRS |
| App Service Plan | `WestEuropePlan` | **Basic B1** (dedicated, always 1 instance) |
| Function App | `fn-orderparser-mnd` | Isolated Worker, .NET 9, win-x64 |
| Event Hub Namespace | `evhns-orderparser` | Basic, 1 Throughput Unit |
| Event Hub | `stream-events` | 2 partitions, 24 h retention |
| Application Insights | `fn-orderparser-mnd` | appId: `05b65ca4-7f4e-4e60-995a-a9db28f496a9` |

> **Why B1, not Consumption:** The Consumption (Dynamic Y1) plan spins up additional instances during HTTP bursts. Because `StreamWorkerService` keeps per-subject `monpstate*` state in process memory, splitting load across two instances would send different subjects' events to different session maps, causing incorrect aggregation. The Basic B1 plan is a dedicated host that never scales out — exactly one instance handles all events at all times.

The Event Hub namespace uses the **Basic tier**. The namespace-level connection string is stored in the Function App's `EventHubConnection` application setting and covers all event hubs within the namespace.

The native DLL (`stream_monitor.dll`) is included in the deployment package via the `.csproj` item:
```xml
<None Include="..\build\stream_monitor.dll">
  <CopyToOutputDirectory>PreserveNewest</CopyToOutputDirectory>
  <CopyToPublishDirectory>Always</CopyToPublishDirectory>
</None>
```

The Function App's .NET runtime version must be set to v9.0:
```
az functionapp config set --name fn-orderparser-mnd \
    --resource-group rg-orderparser --net-framework-version v9.0
```

---

## 10. End-to-End Data Flow

The following trace shows two interleaved orders flowing concurrently through the system.

```
Two producers running in parallel (demo_eventhub.ps1 background jobs):

  Producer A                              Producer B
  POST /api/stream-event                  POST /api/stream-event
  { subjectId: "ORD-1",                  { subjectId: "ORD-2",
    eventType: "ORDER_CREATED", ts: 1000 }  eventType: "ORDER_CREATED", ts: 2000 }
        |                                        |
        +--- both arrive at Function App in any order ---+
        |
        v
StreamEventFunction.PostEvent
    |
    | _worker.Enqueue(msg)  [writes to Channel<StreamEventMessage?>]
    | returns HTTP 202 immediately
    |
    v
StreamWorkerService (BackgroundService, single reader loop)
    |
    | msg = { ORD-1, ORDER_CREATED, 1000 }
    | session.PushNamed("ORDER_CREATED", "ORD-1", 1000)
    |   --> stream_session_push_named()
    |       --> map_get_or_create("ORD-1")  [creates SubjectSession; calls plugin to alloc ps + ctx]
    |       --> stream_grammar_push_event(ss->ps, "ORDER_CREATED", "ORD-1", 1000, ss->ctx)
    |           [plugin: event_name_to_type → token; monpush_parse]
    |           --> LALR shift; speculative clone: REJECT (not a complete order yet)
    |           --> g_snapshot_updated = 0 → return STREAM_PUSH_MORE
    |   --> StreamPushResult.More  (no snapshot update)
    |
    | msg = { ORD-2, ORDER_CREATED, 2000 }
    | session.PushNamed("ORDER_CREATED", "ORD-2", 2000)
    |   --> map_get_or_create("ORD-2")  [creates separate SubjectSession; ORD-1's state untouched]
    |   --> stream_grammar_push_event(...) → STREAM_PUSH_MORE
    |
    | [... PAYMENT_AUTHORIZED, INVENTORY_RESERVED, SHIPMENT_CREATED arrive for both subjects
    |      in interleaved order; each goes to its own monpstate* via the plugin ...]
    |
    | msg = { ORD-1, ORDER_COMPLETED, 6000 }
    | session.PushNamed("ORDER_COMPLETED", "ORD-1", 6000)
    |   --> stream_grammar_push_event(ss->ps, "ORDER_COMPLETED", "ORD-1", 6000, ss->ctx)
    |       --> monpush_parse: shift; speculative clone reduces to order, clone accepts
    |       --> on_valid_prefix fires: g_snapshot_updated = 1
    |       --> default reductions: order action writes ctx->latest_order
    |       --> g_snapshot_updated = 1 → return STREAM_PUSH_SNAPSHOT
    |   --> stream_grammar_merge_result(ms->aggregate, ss->ctx)
    |       [plugin: merge_order_into_stats → aggregate: totalPhrases=1, completedOrders=1]
    |   --> stream_grammar_get_snapshot_json(ms->aggregate, buf, buf_sz)
    |   --> return STREAM_PUSH_SNAPSHOT
    | completions=1; _store.Update(json, 1, eventsReceived)
    |
    | msg = { ORD-2, ORDER_COMPLETED, 7000 }
    |   --> same flow for ss_ORD2
    |   --> merge: totalPhrases=2, completedOrders=2, totalDurationMs=10000
    |   --> return STREAM_PUSH_SNAPSHOT
    | completions=2; _store.Update(json, 2, eventsReceived)
    |
    v
GET /api/stream-snapshot
    |
    | state = _store.Current  [volatile read, lock-free]
    | JsonDocument.Parse(state.Json)
    |
    v
HTTP 200:
{
  "completionsRecognised": 2,
  "eventsReceived": 10,
  "snapshot": {
    "totalPhrases": 2,
    "completedOrders": 2,
    "cancelledOrders": 0,
    "paymentFailures": 0,
    "inventoryFailures": 0,
    "slaBreaches": 0,
    "totalDurationMs": 10000,
    "lastSubjectId": "ORD-2",
    "lastStatus": "COMPLETED",
    "lastDurationSeconds": 5.000,
    "lastSlaBreached": false
  }
}
```

---

## 11. The Snapshot Timing Problem and Its Solution

This section documents the most technically subtle aspect of the implementation, which required careful analysis of the LALR state machine internals.

### 11.1 The Naive Approach (Wrong)

The obvious implementation reads attribute values from the clone's value stack top inside the callback:

```c
static int on_valid_prefix(monpstate *ps, monpstate *completed, MONSTYPE const *result) {
    OrderAttrs *o = &result->order;   // WRONG: clone state is inconsistent
    // capture snapshot from o ...
    return 0;
}
```

In testing, this produced stale or incorrect values because of a structural inconsistency in the clone at callback time.

### 11.2 Root Cause: State Stack vs Value Stack Inconsistency

Inspecting the generated `monpush_parse` code reveals the exact injection point:

```c
yystate = yyn;
*++yyvsp = yylval;    // LINE A: value stack incremented (now has N entries)
*++yylsp = yylloc;
yychar = YYEMPTY;

/* Speculative check here */   // LINE B: check fires
if (yyps->yyprefix_callback) { ... }

goto yynewstate;   // LINE C: *++yyssp = yystate (state stack incremented to N entries)
```

At line B, the value stack has been incremented (N entries) but the state stack has not yet been incremented (N-1 entries). The clone created at this point therefore has an **inconsistent state**: value stack depth N, state stack depth N-1.

When the clone executes its reductions (to check whether EOF is acceptable), the LALR GOTO table is indexed by the state stack — which is one entry short. This leads to the wrong GOTO state, causing the clone to compute incorrect attribute values for nonterminals that span multiple levels of the value stack.

### 11.3 The Fix: Deferred Snapshot Capture

After `monpush_parse` **returns**, the live parser has performed all default reductions for the newly shifted token. These reductions execute with a **consistent state stack** (the `goto yynewstate` has completed). The grammar actions in these reductions write the fully-computed `OrderAttrs` to `ctx->latest_order`.

The correct approach:

1. The callback **only sets a flag**: `g_snapshot_updated = 1` (thread-local, inside `mon_plugin.c`).
2. After `monpush_parse` returns, if the flag is set, read `ctx->latest_order` from the live parser's context:

```c
// inside stream_grammar_push_event() in mon_plugin.c:
g_snapshot_updated = 0;
int rc = monpush_parse((monpstate *)ps, token, &val, &loc, ctx);
// live parser has now performed default reductions with consistent state

if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
// caller then reads ctx->latest_order via stream_grammar_merge_result()
```

This guarantees that the captured attributes reflect the fully-reduced state of the live parser, not the clone's partially-consistent computation.

---

## 12. The BackgroundService Session Model

### 12.1 Why Not Replay?

An earlier design used an Azure Durable Entity that persisted every event to Table Storage and replayed the full event log through a fresh parser session on each call. This is **O(n) per event** overall (O(n) replay for the nth event), making it O(n²) for a stream of n events.

This directly contradicts the thesis claim that re-parsing the entire log for each new event is computationally infeasible for streaming use cases. It was abandoned in favour of a persistent in-memory session.

### 12.2 The BackgroundService Approach

The `StreamWorkerService` keeps a single `StreamParserSession` alive for the entire process lifetime. Each event is pushed exactly once — O(1) per event, O(n) total for n events. The `StreamParserSession` wraps the native `MultiSession`, which in turn holds the per-subject `SubjectMap` with all active `monpstate*` instances.

The key insight: the LALR push parser already provides exactly the incremental interface needed. The state stack in each `monpstate*` represents the current parse frontier for that subject; it is the natural serialisation of "how much of this subject's event sequence has been processed". There is no need to store the event log or replay it.

### 12.3 Thread Safety

The `StreamWorkerService` channel uses `SingleReader = true`. The session is only ever touched by the single background reader. HTTP function threads communicate with the worker via the thread-safe `Channel<T>` write API and read results from the `SnapshotStore` via a volatile reference, with no locking on the critical path.

| Operation | Thread | Mechanism |
|---|---|---|
| Enqueue event | HTTP thread | `Channel.Writer.TryWrite` (lock-free) |
| Process event | Background thread | `Channel.Reader.ReadAllAsync` |
| Write snapshot | Background thread | `SnapshotStore._current = new(...)` (volatile write) |
| Read snapshot | HTTP thread | `SnapshotStore.Current` (volatile read) |

---

## 13. Per-Subject Parser Sessions and True Concurrency

### 13.1 The Interleaving Problem

A single LALR parser processes one token at a time in a fixed grammar over one sequence. If events from two subjects are interleaved at the token level — for example:

```
ORDER_CREATED(ORD-1), ORDER_CREATED(ORD-2), PAYMENT_AUTHORIZED(ORD-1), ...
```

the parser sees two `ORDER_CREATED` tokens in a row, which is not a valid prefix of any production rule. It immediately returns a parse error (REJECT).

Before the per-subject architecture, the original grammar addressed this by making `log` the start symbol with left-recursive accumulation: `log : log order | order`. This required each subject's events to arrive as a complete, non-interleaved block. Genuine concurrency — multiple subjects emitting events simultaneously — was not possible.

### 13.2 The Solution: One Parser Per Subject

The grammar start symbol is changed to `order` — a single phrase. The DLL maintains a hash map of subject IDs to `SubjectSession` structs, each containing its own `monpstate*`. The LALR tables are shared (read-only, generated once by Bison), but the state stacks are independent per subject.

When `stream_session_push_named("ORDER_CREATED", "ORD-2", ...)` arrives, the DLL routes the token to `ss_ORD2->ps`. The state of `ss_ORD1->ps` is completely unaffected. Any interleaving of tokens from different subjects is therefore safe.

### 13.3 Accumulation Moved to C Code

With the grammar start symbol being `order` (a single phrase), there is no grammar nonterminal to accumulate across multiple orders. The `log` rules and `merge_log_stats` function are removed from the grammar. Instead, `merge_order_into_stats` in `stream_monitor.c` accumulates each completed `OrderAttrs` into the `MultiSession.aggregate LogStats`. This is functionally equivalent to what the grammar actions did, but the accumulation is now explicit C code rather than a grammar semantic rule.

### 13.4 Verified: Concurrent Multi-Source Ingestion

The `demo_eventhub.ps1` script launches N PowerShell background jobs in parallel, each representing an independent order source sending its own event sequence with random per-event delays. All jobs run simultaneously — their HTTP requests arrive at the Azure Function App concurrently. Tested with 6 concurrent order sources against the live Azure deployment:

```
completedOrders   expected=6  actual=6  [OK]
cancelledOrders   expected=0  actual=0  [OK]
paymentFailures   expected=0  actual=0  [OK]
inventoryFailures expected=0  actual=0  [OK]
slaBreaches       expected=2  actual=2  [OK]
All checks PASSED.
```

---

## 14. Grammar Pluggability

The system is designed so that **any** grammar compiled with the custom Bison skeleton can replace the order-log grammar without modifying any .NET code — and without modifying the generic C runtime.

### What must be replaced

| File | Role |
|---|---|
| `grammar/mon.y` | The CFG and semantic rules for the new domain |
| `src/mon_plugin.c` | Implements `stream_grammar.h` for the new grammar |
| `generated/mon.tab.c`, `generated/mon.tab.h` | Regenerated by Bison from the new grammar |

### What stays unchanged

| Layer | Files |
|---|---|
| .NET host | Everything in `dotnet/` — P/Invoke wrapper, `StreamWorkerService`, `SnapshotStore`, HTTP functions, Event Hub trigger, data models |
| C runtime | `src/stream_monitor.c` — the generic SubjectMap and session lifecycle |
| ABI contracts | `include/stream_monitor_api.h`, `include/stream_grammar.h` |

The JSON snapshot schema changes with the grammar, but the HTTP layer embeds it opaquely — the .NET host never inspects field names.

### Plugging in a new grammar

1. Write the new grammar file with `%define api.push-pull push`, `%define api.prefix {mon}`, and synthesised attribute rules. Use `%start phrase` (or any name) for a single-phrase start symbol.
2. Compile: `wsl bison -d -o generated/mon.tab.c grammar/new_grammar.y`
3. Write a new `*_plugin.c` that implements the nine `stream_grammar_*` functions declared in `include/stream_grammar.h`: token name lookup, parser/context/aggregate lifecycle, `push_event` (wrapping `monpush_parse`), `merge_result`, and `get_snapshot_json`.
4. Update `build.bat` to reference the new plugin file instead of `mon_plugin.c`.
5. Run `build.bat` to produce a new `stream_monitor.dll`.
6. Drop the new DLL into the Function App — no .NET changes, no changes to `stream_monitor.c`.

---

## 15. Build System

**File:** `build.bat`

```bat
:: Step 1: Regenerate parser tables from grammar via WSL bison
wsl bison -d -o generated/mon.tab.c grammar/mon.y

:: Step 2: Build stream_monitor.dll (MSVC, x64)
cl /nologo /MD /W3 /DSTREAM_MONITOR_EXPORTS
   src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c
   /I generated /I include
   /LD /Fe:build\stream_monitor.dll
   /link /IMPLIB:build\stream_monitor.lib

:: Step 3: Build stream_test.exe (statically linked test driver)
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC
   src\main.c src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c
   /I generated /I include
   /Fe:build\stream_test.exe
```

GNU Bison runs inside WSL using the custom build. MSVC (`cl.exe`) is invoked from the VS 2022 BuildTools environment. The two build steps are deliberately separated so the grammar can be regenerated independently of the DLL.

---

## 16. Running the Demo

### Prerequisites

- Azure Functions Core Tools (`func` CLI)
- The custom Bison build in WSL
- VS 2022 BuildTools (for `cl.exe`)
- .NET 9 SDK

### Build the DLL

```powershell
powershell -Command "& cmd.exe /c 'C:\path\to\build.bat'"
```

### Local (HTTP path only)

```powershell
# Terminal 1: start Functions host
cd dotnet
func start

# Terminal 2: run sequential demo
.\demo.ps1    # defaults to http://localhost:7071

# Or: bulk stress test (50 orders, 4 outcome profiles)
.\demo_bulk.ps1 -OrderCount 50 -Seed 42
```

### Against the live Azure Function

```powershell
# Sequential annotated demo
.\demo.ps1 -Base https://fn-orderparser-mnd.azurewebsites.net -Key <host-key>

# Bulk stress test (100 orders, milestone snapshots every 10)
.\demo_bulk.ps1 -Base https://fn-orderparser-mnd.azurewebsites.net `
                -Key <host-key> -OrderCount 100 -Seed 42

# Concurrent multi-source test via Event Hub (N parallel background jobs)
.\demo_eventhub.ps1 -Key <host-key> -OrderCount 6
```

The host-level function key can be retrieved with:
```
az functionapp keys list --name fn-orderparser-mnd --resource-group rg-orderparser
```

### Event Hub path

Publish JSON messages to the `stream-events` hub in the `evhns-orderparser` namespace:

```json
{ "subjectId": "ORD-001", "eventType": "ORDER_CREATED", "timestampMs": 1000 }
```

Messages are routed automatically through `EventHubIngestFunction` -> `StreamWorkerService.Enqueue` -> `StreamParserSession.PushNamed` -> `stream_session_push_named` in the DLL.

---

## 17. Verified Output

### Sequential demo (demo.ps1) — 3 orders

```
[ Order 1 ]  ORD-FAST-001 -- Success, 45 s (no SLA breach)

  +-- Aggregate attributes (1 phrase(s) recognised) ------
  |  totalPhrases       : 1
  |  completedOrders    : 1
  |  cancelledOrders    : 0
  |  paymentFailures    : 0
  |  slaBreaches        : 0
  |  totalDurationMs    : 45000 ms
  |  lastSubjectId      : ORD-FAST-001
  |  lastStatus         : COMPLETED
  |  lastDuration       : 45.0 s  (within SLA)

[ Order 2 ]  ORD-FAIL-001 -- Payment failure, cancelled

  +-- Aggregate attributes (2 phrase(s) recognised) ------
  |  totalPhrases       : 2
  |  completedOrders    : 1
  |  cancelledOrders    : 1
  |  paymentFailures    : 1
  |  slaBreaches        : 0
  |  totalDurationMs    : 48500 ms
  |  lastSubjectId      : ORD-FAIL-001
  |  lastStatus         : CANCELLED
  |  lastDuration       : 3.5 s  (within SLA)

[ Order 3 ]  ORD-SLA-001 -- Success but SLA BREACH (220 s > 120 s threshold)

  +-- Aggregate attributes (3 phrase(s) recognised) ------
  |  totalPhrases       : 3
  |  completedOrders    : 2
  |  cancelledOrders    : 1
  |  paymentFailures    : 1
  |  slaBreaches        : 1  *** SLA VIOLATION ***
  |  totalDurationMs    : 268500 ms
  |  lastSubjectId      : ORD-SLA-001
  |  lastStatus         : COMPLETED
  |  lastDuration       : 220.0 s  *** BREACH (> 120 s) ***
```

### Concurrent multi-source test (demo_eventhub.ps1) — 6 parallel producers

```
========================================================
  Event Hub Live Test -- 6 concurrent order sources
  Host  : https://fn-orderparser-mnd.azurewebsites.net
  Seed  : 42  (reproducible)
========================================================

  Expected:
    completedOrders   : 6
    cancelledOrders   : 0
    paymentFailures   : 0
    inventoryFailures : 0
    slaBreaches       : 2

  Producer results:
    EH-ORD-001  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)
    EH-ORD-002  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)
    EH-ORD-003  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)
    EH-ORD-004  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)
    EH-ORD-005  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)
    EH-ORD-006  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)

  6 / 6 recognised (100%)

  +-- Final snapshot (6 / 6 phrases) -----------
  |  totalPhrases       : 6
  |  completedOrders    : 6
  |  cancelledOrders    : 0
  |    paymentFailures  : 0
  |    inventoryFailures: 0
  |  slaBreaches        : 2  (33.3% of orders)  *** SLA VIOLATIONS ***
  |  totalDurationMs    : 444000 ms
  +--------------------------------------------------------------

  Validation (expected vs actual):
    completedOrders        expected=  6  actual=  6  [OK]
    cancelledOrders        expected=  0  actual=  0  [OK]
    paymentFailures        expected=  0  actual=  0  [OK]
    inventoryFailures      expected=  0  actual=  0  [OK]
    slaBreaches            expected=  2  actual=  2  [OK]

  All checks PASSED.
```

The output confirms:

- **Incremental accumulation**: `totalPhrases` advances with each completed phrase, regardless of the order in which subjects finish.
- **True concurrency**: 6 independent order sources sent events simultaneously; the per-subject session map handled arbitrary token-level interleaving without any parse errors.
- **Correct attribute merging**: all KPI fields accumulate correctly across heterogeneous outcomes.
- **SLA detection**: two orders with total durations exceeding 120 seconds are correctly flagged.
- **O(1) per event**: no replay; each token is pushed exactly once to the subject's own `monpstate*`.
- **Snapshot timing correctness**: all values reflect the live parser's fully-reduced state after the final token of each phrase, not the speculative clone's partially-consistent computation.

### Bulk stress test (demo_bulk.ps1) — 100 orders, 4 outcome profiles

```
====================================================
  Bulk Streaming Monitor -- 100-order stress test
  Host   : https://fn-orderparser-mnd.azurewebsites.net
====================================================

  Expected breakdown:
    Success (fast, <= 120 s)  : 48
    Success (SLA breach)      : 23
    Payment failure           : 17
    Inventory failure         : 12
    Total orders              : 100

  [ milestone snapshots every 10 orders ... ]

  +-- FINAL (100 phrase(s) recognised)
  |  totalPhrases       : 100
  |  completedOrders    : 71
  |  cancelledOrders    : 29
  |    paymentFailures  : 17
  |    inventoryFailures: 12
  |  slaBreaches        : 23  (23% of all orders)  *** SLA VIOLATIONS ***
  |  totalDurationMs    : 8730170 ms
  |  last: ORD-0100         CANCELLED    5.7 s
  +------------------------------------------------------------

  Validation (expected vs actual):
    completedOrders          expected= 71  actual= 71  [OK]
    cancelledOrders          expected= 29  actual= 29  [OK]
    paymentFailures          expected= 17  actual= 17  [OK]
    inventoryFailures        expected= 12  actual= 12  [OK]
    slaBreaches              expected= 23  actual= 23  [OK]
```

All five validation checks pass. The milestone snapshots confirm that accumulation is correct at every intermediate point (every 10 orders), not just at the end.
