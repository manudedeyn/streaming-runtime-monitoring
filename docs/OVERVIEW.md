# System Overview: Incremental Attribute Grammar Evaluation for Streaming Runtime Monitoring

## Research Context

This system is a proof-of-concept for the thesis:

> **"Incremental Attribute Grammar Evaluation for Streaming Runtime Monitoring"**

The central research question:

> Can attribute grammars be evaluated *incrementally* over an *unbounded event stream* — producing fully-reduced synthesised attribute values at each phrase boundary — without replaying the stream, without waiting for it to terminate, and without disrupting the live parser's state?

The answer demonstrated here is **yes**. The key mechanism is a custom GNU Bison extension that performs *speculative prefix checking* via state cloning after each token shift. The broader system wraps this in a generic multi-subject streaming runtime and exposes it through a language-agnostic C ABI.

---

## What Is Novel

Standard attribute grammar evaluators assume a **complete parse tree** exists before evaluation begins. For a streaming monitor, the parse tree is never complete — the stream is unbounded. Prior approaches fall into two categories, both of which this system avoids:

| Approach | Problem |
|---|---|
| **Batch evaluation**: buffer all events, parse at query time | O(n) replay cost per query; unbounded memory |
| **CEP / rule engines**: hand-coded pattern matching | No formal semantics; attributes must be computed imperatively |

This system achieves:
- **O(1) per event**: each token is pushed once; the LALR state stack is the parse frontier
- **Formal attribute semantics**: production rules with synthesised attribute equations, declared in the grammar file
- **Phrase-boundary detection**: speculative EOF injection into a clone detects when a phrase is complete without disrupting the live parser
- **Multi-subject concurrency**: each monitored subject has an independent parser state; arbitrary event interleaving is safe

---

## High-Level Architecture

```
  ┌──────────────────────────────────────────────────────────────────┐
  │                     EVENT SOURCES                                 │
  │   (Azure Event Hub, HTTP POST, test scripts, bench.exe)          │
  └──────────────────────────┬───────────────────────────────────────┘
                             │  events: {subjectId, eventType, timestampMs}
                             ▼
  ┌──────────────────────────────────────────────────────────────────┐
  │              STREAM SESSION API  (stream_monitor_api.h)          │
  │  stream_session_create / push_named / get_snapshot_json /destroy │
  │  Grammar-agnostic 4-function C ABI. Never changes.              │
  └──────────────────────────┬───────────────────────────────────────┘
                             │  opaque void* handles
                             ▼
  ┌─────────────────────────────────────────────────────────────────────┐
  │              GENERIC RUNTIME  (stream_monitor.c)                    │
  │                                                                     │
  │  SubjectMap (256-slot hash table, djb2 + linear probe)             │
  │    key: subjectId string                                            │
  │    val: SubjectSession { ps*, ctx*, completed, dead }              │
  │                                                                     │
  │  On push_named:                                                     │
  │    1. Look up / create SubjectSession for subjectId                │
  │    2. Delegate to grammar plugin: stream_grammar_push_event        │
  │    3. On SNAPSHOT: merge ctx into aggregate; mark completed        │
  │    4. On REJECT: mark dead                                          │
  │                                                                     │
  │  MultiSession { subjects: SubjectMap, aggregate: void* }           │
  └──────────────────────────┬───────────────────────────────────────┘
                             │  stream_grammar_* calls (stream_grammar.h)
                             ▼
  ┌──────────────────────────────────────────────────────────────────┐
  │              GRAMMAR PLUGIN  (*_plugin.c)                        │
  │                                                                  │
  │  Three interchangeable plugins (swap in build, runtime unchanged)│
  │                                                                  │
  │  mon_plugin.c      ──── grammar/mon.y      (order lifecycle)    │
  │  tx_plugin.c       ──── grammar/tx.y       (payment tx)         │
  │  pipeline_plugin.c ──── grammar/pipeline.y (CI/CD pipeline)     │
  │                                                                  │
  │  Each plugin implements:                                         │
  │    token name → Bison token integer lookup                       │
  │    monpstate* / txpstate* / pippstate* lifecycle                 │
  │    speculative prefix callback (sets thread-local flag)          │
  │    attribute merging into aggregate                              │
  │    JSON serialisation of aggregate                               │
  └──────────────────────────┬───────────────────────────────────────┘
                             │  yypush_parse / yypstate_clone
                             ▼
  ┌──────────────────────────────────────────────────────────────────┐
  │          CUSTOM BISON LALR(1) PUSH PARSER                       │
  │          (generated/mon.tab.c, tx.tab.c, pipeline.tab.c)        │
  │                                                                  │
  │  Standard skeleton PLUS:                                        │
  │    yypstate_clone          — deep-copy state/value/loc stacks   │
  │    yy_check_valid_prefix   — clone + push EOF; return clone or 0│
  │    yypstate_set_prefix_callback — register speculative callback  │
  │                                                                  │
  │  LALR tables (action/goto): read-only, shared across all        │
  │  subjects using the same grammar.                               │
  │  State stacks: one per subject, owned by plugin via SubjectMap. │
  └──────────────────────────────────────────────────────────────────┘
```

---

## Component Inventory

### Grammar Files (`grammar/`)

Three domain grammars, all compiled with the same custom Bison binary:

| File | Domain | Tokens | Productions | SLA threshold |
|---|---|---|---|---|
| `mon.y` | E-commerce order lifecycle | 8 | 3 top-level flows | 120 s |
| `tx.y` | Payment transaction | 5 | 3 flows | 30 s |
| `pipeline.y` | CI/CD pipeline run | 8 | 4 flows | 600 s |

Each grammar defines:
- The token set (terminal symbols)
- The production rules (context-free grammar)
- Semantic attribute types (`%code requires` block)
- Synthesised attribute equations (`%%` section)
- A `*Ctx` struct that carries the completed phrase attributes out of the parser

### Generated Files (`generated/`)

Bison produces a pair of files per grammar:

| Grammar | C source | Header |
|---|---|---|
| order | `mon.tab.c` | `mon.tab.h` |
| tx | `tx.tab.c` | `tx.tab.h` |
| pipeline | `pipeline.tab.c` | `pipeline.tab.h` |

Each header exports: token value constants (`ORDER_CREATED`, `TX_INITIATED`, etc.), the `YYSTYPE` union (semantic value union), the `YYLTYPE` struct (location type), and the push-parser API (`monpstate_new`, `monpush_parse`, `monpstate_set_prefix_callback`, etc.).

### Interface Headers (`include/`)

| File | Purpose | Used by |
|---|---|---|
| `stream_monitor_api.h` | External ABI: 4 exported functions | .NET P/Invoke, test drivers |
| `stream_grammar.h` | Internal plugin contract: 11 functions | `stream_monitor.c` ↔ `*_plugin.c` |

### C Sources (`src/`)

| File | Role | Grammar-specific? |
|---|---|---|
| `stream_monitor.c` | Generic runtime: SubjectMap, session lifecycle | No — never changes |
| `mon_plugin.c` | Order grammar plugin | Yes |
| `tx_plugin.c` | Transaction grammar plugin | Yes |
| `pipeline_plugin.c` | Pipeline grammar plugin | Yes |
| `main.c` | Interactive order-grammar test driver | Yes (uses order events) |
| `bench.c` | Generic benchmark driver | No — calls `stream_grammar_bench_events()` |

### Scripts (`scripts/`)

| File | Purpose |
|---|---|
| `run_bench.ps1` | Run all three benchmarks and print a comparison table |
| `demo.ps1` | Simple local demo: push order events interactively |
| `demo_bulk.ps1` | Send 50 sequential orders to the Azure Function App |
| `demo_eventhub.ps1` | Concurrent demo: 6 parallel background jobs via Azure |

### Build Outputs (`build/`)

| Binary | Description |
|---|---|
| `stream_monitor.dll` | Order grammar DLL for Azure Function App |
| `stream_monitor.lib` | Import library for static linking |
| `stream_test.exe` | Interactive order-grammar test driver |
| `bench_order.exe` | Order-grammar benchmark |
| `bench_tx.exe` | Transaction-grammar benchmark |
| `bench_pipeline.exe` | Pipeline-grammar benchmark |

---

## Data Flow Through the System (Single Event)

The following trace follows one event from its arrival to the moment the aggregate is updated.

```
Caller: stream_session_push_named(session, "ORDER_COMPLETED", "ORD-001", 6000)
  │
  │  stream_monitor.c: map_get_or_create("ORD-001")
  │    └─ SubjectSession found: {ps=0x..., ctx=0x..., completed=0, dead=0}
  │
  │  stream_grammar_push_event(ss->ps, "ORDER_COMPLETED", "ORD-001", 6000, ss->ctx)
  │    └─ mon_plugin.c:
  │         event_name_to_token("ORDER_COMPLETED") → ORDER_COMPLETED (Bison token 264)
  │         Build MONSTYPE val = { order_id="ORD-001", ts=6000 }
  │         monpstate_set_prefix_callback(ps, on_valid_prefix)
  │         g_snapshot_updated = 0
  │         monpush_parse(ps, ORDER_COMPLETED, &val, &loc, ctx)
  │           └─ LALR shift: push ORDER_COMPLETED onto state/value stacks
  │              Speculative check fires:
  │                yypstate_clone(ps) → clone
  │                yypush_parse(clone, YYEOF, ...) → 0 (accepted!)
  │                on_valid_prefix(ps, clone, ...) → g_snapshot_updated = 1
  │                yypstate_delete(clone)
  │              Default reductions execute (with consistent state stack):
  │                success_flow action: $$.final_ts=6000, $$.success=1, "COMPLETED"
  │                order action: copies order_id, created_ts; calls finalize_order;
  │                              ctx->latest_order = fully-computed OrderAttrs
  │         returns: g_snapshot_updated=1 → STREAM_PUSH_SNAPSHOT
  │
  │  stream_monitor.c: result == STREAM_PUSH_SNAPSHOT
  │    stream_grammar_merge_result(ms->aggregate, ss->ctx)
  │      └─ mon_plugin.c: merge_order_into_stats(aggregate, &ctx->latest_order)
  │           aggregate.total_orders++
  │           aggregate.completed_orders++
  │           aggregate.total_duration_ms += 5000  (6000 - 1000 ms)
  │           aggregate.sla_breached? No (5s < 120s threshold)
  │    ss->completed = 1
  │    ms->has_snapshot = 1
  │    return STREAM_PUSH_SNAPSHOT
  │
  ▼
Caller: STREAM_PUSH_SNAPSHOT received
  stream_session_get_snapshot_json(session, buf, sizeof(buf))
    └─ stream_grammar_get_snapshot_json(ms->aggregate, buf, buf_sz)
         └─ snprintf: {"totalPhrases":1,"completedOrders":1,...}
```

---

## Key Design Decisions

### Why a Per-Subject Parser Map?

LALR parsers are deterministic finite automata over token sequences. If events from two different subjects are interleaved at the token level (e.g., `ORDER_CREATED(A), ORDER_CREATED(B), ...`), the parser sees two consecutive `ORDER_CREATED` tokens, which is not a valid prefix of any production. It immediately issues a parse error.

Giving each subject its own parser state — with shared (read-only) LALR tables but independent stacks — solves this completely. The hash map in `stream_monitor.c` routes each event to the correct `monpstate*`.

### Why Synthesised Attributes Only?

Synthesised attributes flow strictly bottom-up (from leaves to root in the parse tree). They can be computed incrementally in a single left-to-right pass, which maps exactly onto the token-by-token push interface. Inherited attributes would require passing values downward (root to children), which would require a second pass over already-shifted tokens — incompatible with the streaming, no-replay model. The thesis is explicitly scoped to synthesised attributes; inherited attributes are identified as future work.

### Why a Thread-Local Flag Rather Than Reading From the Clone?

The speculative callback fires at a moment when the live parser's state stack and value stack are **transiently inconsistent**: the value stack has been incremented for the new token, but the state stack has not yet been incremented (`goto yynewstate` has not executed). The clone inherits this inconsistency. Reading attribute values from the clone's value stack at callback time produces incorrect results.

The fix is to use the callback only to set a flag (`g_snapshot_updated = 1`), and to read the attribute values from `ctx->latest_order` **after `monpush_parse` returns** — at which point the live parser has completed all default reductions with a fully consistent stack.

This is documented in detail in [`SPECULATIVE_PARSING.md`](SPECULATIVE_PARSING.md).

### Why a 256-Slot Hash Map?

The hash map serves the benchmark's working set of 100 subjects per session wave. A 256-slot power-of-two table gives a load factor of ~39% at 100 entries, which is well within the range where open addressing with linear probing has O(1) average-case lookup. For production use with larger subject counts, the map size would need to grow (or the design would shift to a dynamic hash table).

---

## Related Documents

| Document | Contents |
|---|---|
| [`SPECULATIVE_PARSING.md`](SPECULATIVE_PARSING.md) | Custom Bison extension mechanics, cloning, snapshot timing problem |
| [`GRAMMARS.md`](GRAMMARS.md) | All three grammars: rules, attributes, LALR analysis |
| [`PLUGIN_INTERFACE.md`](PLUGIN_INTERFACE.md) | `stream_grammar.h` contract, tutorial for adding a new grammar |
| [`RUNTIME.md`](RUNTIME.md) | `stream_monitor.c` internals: SubjectMap, session lifecycle |
| [`BENCHMARK.md`](BENCHMARK.md) | Benchmark methodology, metrics definition, results, thesis interpretation |
| [`BUILD.md`](BUILD.md) | Build prerequisites, step-by-step instructions, troubleshooting |
| [`SYSTEM_DESIGN.md`](SYSTEM_DESIGN.md) | Full system design including .NET host, Azure infrastructure, end-to-end traces |
| [`DEMO_GUIDE.md`](DEMO_GUIDE.md) | Promotor walkthrough: demo script, anticipated questions, Azure metrics |
