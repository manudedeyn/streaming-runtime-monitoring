# Grammar Reference: Three Domain Grammars

This document describes all three grammars included in the system. Each grammar:
- Is written for the custom Bison push-parser skeleton (`%define api.push-pull push`)
- Uses a unique `api.prefix` to avoid symbol collisions when multiple grammars are compiled together
- Defines synthesised attributes only (bottom-up, single-pass evaluation)
- Has a single-phrase start symbol (one parser instance = one complete lifecycle event sequence)
- Is free of LALR(1) conflicts and free of spurious intermediate accepting prefixes

---

## Grammar Design Principles

### Single-Phrase Start Symbol

All three grammars use a **single-phrase start symbol** rather than a log-level accumulation rule. This is the key structural change that enables per-subject concurrency.

The classical approach would use:
```
log : log phrase | phrase   /* left-recursive accumulation */
```

This fails for interleaved multi-subject streams because two consecutive `ORDER_CREATED` tokens (from two different subjects) are not a valid prefix of any `log` production.

Instead, each grammar's start symbol describes exactly **one complete lifecycle**. Accumulation across multiple subjects is performed by the C runtime (`stream_monitor.c`) and the grammar plugin, not by the grammar itself.

### No Spurious Intermediate Accepting Prefixes

A grammar action is said to produce a **spurious intermediate accepting prefix** if the speculative clone (see `SPECULATIVE_PARSING.md`) fires the callback at a point that is not the phrase boundary the caller intended to observe.

For example, if the grammar had:
```
transaction : TX_INITIATED TX_AUTHORIZED TX_SETTLED
            | TX_INITIATED TX_AUTHORIZED TX_SETTLED TX_REFUNDED
```

Then after `TX_INITIATED TX_AUTHORIZED TX_SETTLED`, the clone would accept (because `TX_SETTLED` completes the first alternative). The callback fires, the subject is marked complete, and the subsequent `TX_REFUNDED` is silently ignored — the final outcome is wrong.

Each grammar in this system is designed so that **each path terminates with a unique final token** not shared by any other path or any intermediate position. This guarantees that the speculative check fires at most once per phrase, and only at the correct boundary.

### Attribute Computation Pattern

Every grammar follows the same structural pattern for attribute computation:

1. **Terminal tokens** carry `EventData`-equivalent structs (subject ID + timestamp) set by the plugin before each `push_parse` call.
2. **Flow nonterminals** (`success_flow`, `declined_flow`, etc.) initialise a result struct and set the outcome flags and final timestamp.
3. **The start symbol** (`order`, `transaction`, `pipeline`) combines the opening token's data (subject ID, start timestamp) with the flow result, calls a `finalize_*` function to compute derived attributes (duration, SLA), and writes the result to `ctx->latest_*`.

The `finalize_*` function computes:
```c
duration_seconds = (final_ts - start_ts) / 1000.0;
sla_breached     = (duration_seconds > SLA_THRESHOLD) ? 1 : 0;
```

---

## Grammar 1: Order Lifecycle (`grammar/mon.y`)

**Bison prefix:** `mon`  
**Generated files:** `generated/mon.tab.c`, `generated/mon.tab.h`  
**Plugin:** `src/mon_plugin.c`  
**SLA threshold:** 120 seconds

### Domain

E-commerce order lifecycle. Each order passes through a sequence of events from creation to completion or cancellation. The grammar recognises three possible outcomes.

### Token Set

| Token | Meaning |
|---|---|
| `ORDER_CREATED` | Order placed by customer |
| `PAYMENT_AUTHORIZED` | Payment authorisation succeeded |
| `PAYMENT_FAILED` | Payment authorisation failed |
| `INVENTORY_RESERVED` | Stock allocated for the order |
| `INVENTORY_UNAVAILABLE` | Required stock not available |
| `SHIPMENT_CREATED` | Shipment record created |
| `ORDER_COMPLETED` | Order delivered; lifecycle complete |
| `ORDER_CANCELLED` | Order cancelled; lifecycle complete |

### Production Rules

```
order
    : ORDER_CREATED success_flow
    | ORDER_CREATED payment_failure_flow
    | ORDER_CREATED inventory_failure_flow

success_flow
    : PAYMENT_AUTHORIZED INVENTORY_RESERVED SHIPMENT_CREATED ORDER_COMPLETED

payment_failure_flow
    : PAYMENT_FAILED ORDER_CANCELLED

inventory_failure_flow
    : PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE ORDER_CANCELLED
```

### Flow Paths

```
ORDER_CREATED ──┬── PAYMENT_AUTHORIZED ── INVENTORY_RESERVED ── SHIPMENT_CREATED ── ORDER_COMPLETED
                │                           (success_flow: duration, sla_breached)
                │
                ├── PAYMENT_FAILED ── ORDER_CANCELLED
                │                    (payment_failure_flow)
                │
                └── PAYMENT_AUTHORIZED ── INVENTORY_UNAVAILABLE ── ORDER_CANCELLED
                                          (inventory_failure_flow)
```

### LALR(1) Conflict Analysis

After `ORDER_CREATED`:
- Next `PAYMENT_AUTHORIZED` → shift (2 possible continuations: success or inventory_failure)
- Next `PAYMENT_FAILED` → shift (payment_failure_flow)

After `ORDER_CREATED PAYMENT_AUTHORIZED`:
- Next `INVENTORY_RESERVED` → shift (success_flow)
- Next `INVENTORY_UNAVAILABLE` → shift (inventory_failure_flow)

No lookahead ambiguity exists: the token after `ORDER_CREATED` determines one of two branches, and the token after `PAYMENT_AUTHORIZED` determines the remaining two.

**No LALR(1) conflicts.**

### Intermediate Accepting Prefix Check

Does any strict prefix of a complete phrase constitute its own complete phrase under a different production? No:

- `ORDER_CREATED PAYMENT_AUTHORIZED INVENTORY_RESERVED SHIPMENT_CREATED` — not complete (missing `ORDER_COMPLETED`)
- `ORDER_CREATED PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE` — not complete (missing `ORDER_CANCELLED`)
- `ORDER_CREATED PAYMENT_FAILED` — not complete (missing `ORDER_CANCELLED`)

**No spurious intermediate accepting prefixes.**

### Attribute Types

**`EventData`** (semantic value of every terminal):
```c
typedef struct EventData {
    char      order_id[64];   /* subject identifier */
    long long ts;             /* epoch milliseconds */
} EventData;
```

**`OrderAttrs`** (synthesised attribute of all nonterminals):
```c
typedef struct OrderAttrs {
    char      order_id[64];
    long long created_ts;
    long long final_ts;
    int       success;            /* 1 if completed successfully */
    int       payment_failure;    /* 1 if payment failed */
    int       inventory_failure;  /* 1 if inventory unavailable */
    int       cancelled;          /* 1 if order was cancelled */
    char      final_status[32];   /* "COMPLETED" | "CANCELLED" */
    double    duration_seconds;   /* final_ts - created_ts, in seconds */
    int       sla_breached;       /* 1 if duration_seconds > 120.0 */
} OrderAttrs;
```

**`LogStats`** (session-wide aggregate, updated by plugin after each phrase):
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

**`MonCtx`** (parser context, `%parse-param`):
```c
typedef struct MonCtx {
    int        suppress_output;   /* silences monerror during cloning */
    OrderAttrs latest_order;      /* written by every order-rule action */
} MonCtx;
```

### Example Snapshot JSON

```json
{
  "totalPhrases": 3,
  "completedOrders": 2,
  "cancelledOrders": 1,
  "paymentFailures": 1,
  "inventoryFailures": 0,
  "slaBreaches": 1,
  "totalDurationMs": 268500,
  "lastSubjectId": "ORD-SLA-001",
  "lastStatus": "COMPLETED",
  "lastDurationSeconds": 220.000,
  "lastSlaBreached": true
}
```

---

## Grammar 2: Payment Transaction (`grammar/tx.y`)

**Bison prefix:** `tx`  
**Generated files:** `generated/tx.tab.c`, `generated/tx.tab.h`  
**Plugin:** `src/tx_plugin.c`  
**SLA threshold:** 30 seconds

### Domain

Payment transaction lifecycle. A transaction is initiated and then either settled successfully, declined by the payment provider, or reversed (voided) after authorisation.

### Token Set

| Token | Meaning |
|---|---|
| `TX_INITIATED` | Transaction request submitted |
| `TX_AUTHORIZED` | Authorisation granted by payment provider |
| `TX_SETTLED` | Funds transferred; lifecycle complete |
| `TX_DECLINED` | Authorisation denied; lifecycle complete |
| `TX_REVERSED` | Authorised transaction voided; lifecycle complete |

### Production Rules

```
transaction
    : TX_INITIATED settled_flow
    | TX_INITIATED declined_flow
    | TX_INITIATED reversed_flow

settled_flow
    : TX_AUTHORIZED TX_SETTLED

declined_flow
    : TX_DECLINED

reversed_flow
    : TX_AUTHORIZED TX_REVERSED
```

### Flow Paths

```
TX_INITIATED ──┬── TX_AUTHORIZED ── TX_SETTLED
               │                    (settled_flow)
               │
               ├── TX_DECLINED
               │   (declined_flow)
               │
               └── TX_AUTHORIZED ── TX_REVERSED
                                    (reversed_flow)
```

### LALR(1) Conflict Analysis

After `TX_INITIATED`:
- Next `TX_AUTHORIZED` → shift (2 continuations: settled or reversed)
- Next `TX_DECLINED` → shift (declined_flow, immediately complete after reducing to `transaction`)

After `TX_INITIATED TX_AUTHORIZED`:
- Next `TX_SETTLED` → shift (settled_flow)
- Next `TX_REVERSED` → shift (reversed_flow)

No ambiguity: `TX_DECLINED` vs `TX_AUTHORIZED` distinguishes the single-token vs. multi-token paths. `TX_SETTLED` vs `TX_REVERSED` distinguishes the two authorised paths.

**No LALR(1) conflicts.**

### Why Not Include a Refunded Flow?

An earlier design considered:
```
transaction : TX_INITIATED TX_AUTHORIZED TX_SETTLED
            | TX_INITIATED TX_AUTHORIZED TX_SETTLED TX_REFUNDED
```

This creates a **spurious intermediate accepting prefix**: after `TX_INITIATED TX_AUTHORIZED TX_SETTLED`, the clone would accept (matching the first alternative). The subject would be marked complete on `TX_SETTLED`, and the subsequent `TX_REFUNDED` would be silently ignored.

The `TX_REVERSED` alternative avoids this by using a different pre-final token (`TX_REVERSED` instead of `TX_SETTLED`) that does not appear in any other path. The grammar correctly models "reversed after authorisation" without creating ambiguity or premature phrase detection.

### Intermediate Accepting Prefix Check

- `TX_INITIATED TX_AUTHORIZED` — not complete (missing `TX_SETTLED` or `TX_REVERSED`)
- `TX_INITIATED` — not complete (missing everything)

After `TX_INITIATED TX_DECLINED`, the prefix is exactly the `declined_flow` phrase — this is a legitimate complete phrase, not a spurious one.

**No spurious intermediate accepting prefixes.**

### Attribute Types

**`TxEventData`** (terminal semantic value):
```c
typedef struct TxEventData {
    char      tx_id[64];
    long long ts;
} TxEventData;
```

**`TxAttrs`** (synthesised attribute of all nonterminals):
```c
typedef struct TxAttrs {
    char      tx_id[64];
    long long initiated_ts;
    long long final_ts;
    int       authorized;         /* 1 if TX_AUTHORIZED was seen */
    int       settled;            /* 1 if TX_SETTLED */
    int       declined;           /* 1 if TX_DECLINED */
    int       reversed;           /* 1 if TX_REVERSED */
    char      final_status[32];   /* "SETTLED" | "DECLINED" | "REVERSED" */
    double    duration_seconds;   /* final_ts - initiated_ts, in seconds */
    int       sla_breached;       /* 1 if duration_seconds > 30.0 */
} TxAttrs;
```

**`TxStats`** (session-wide aggregate):
```c
typedef struct TxStats {
    int       total_transactions;
    int       settled;
    int       declined;
    int       reversed;
    int       sla_breaches;
    long long total_duration_ms;
    char      last_tx_id[64];
    char      last_status[32];
    double    last_duration_seconds;
    int       last_sla_breached;
} TxStats;
```

**`TxCtx`** (parser context):
```c
typedef struct TxCtx {
    int     suppress_output;
    TxAttrs latest_tx;
} TxCtx;
```

### Example Snapshot JSON

```json
{
  "totalTransactions": 3,
  "settled": 2,
  "declined": 1,
  "reversed": 0,
  "slaBreaches": 0,
  "totalDurationMs": 4500,
  "lastTxId": "TX-0003",
  "lastStatus": "DECLINED",
  "lastDurationSeconds": 0.800,
  "lastSlaBreached": false
}
```

---

## Grammar 3: CI/CD Pipeline (`grammar/pipeline.y`)

**Bison prefix:** `pip`  
**Generated files:** `generated/pipeline.tab.c`, `generated/pipeline.tab.h`  
**Plugin:** `src/pipeline_plugin.c`  
**SLA threshold:** 600 seconds (10 minutes)

### Note on Generated Type Names

With `%define api.prefix {pip}`, Bison generates:

| Entity | Generated name |
|---|---|
| Parser state type | `pippstate` (pip + pstate) |
| New parser | `pippstate_new()` |
| Delete parser | `pippstate_delete()` |
| Push parse | `pippush_parse()` |
| Set callback | `pippstate_set_prefix_callback()` |
| Semantic value union | `PIPSTYPE` |
| Location type | `PIPLTYPE` |

The double `p` in `pippstate` comes from the prefix `pip` concatenated with `pstate`. This differs from the `mon` and `tx` grammars where the prefix ends in a consonant (`monpstate`, `txpstate`). The plugin must use `pippstate` everywhere — using `pipstate` (single `p`) will cause compile errors because that type is not defined.

### Domain

CI/CD pipeline run lifecycle. A pipeline starts with a build step and can succeed fully (build + tests + deploy) or fail at any stage.

### Token Set

| Token | Meaning |
|---|---|
| `BUILD_STARTED` | Build process initiated |
| `BUILD_PASSED` | Build compiled successfully |
| `BUILD_FAILED` | Build failed; lifecycle complete |
| `TESTS_PASSED` | Test suite passed |
| `TESTS_FAILED` | Test suite failed; lifecycle complete |
| `DEPLOY_STARTED` | Deployment initiated |
| `DEPLOY_SUCCESS` | Deployment completed; lifecycle complete |
| `DEPLOY_FAILED` | Deployment failed; lifecycle complete |

### Production Rules

```
pipeline
    : BUILD_STARTED success_flow
    | BUILD_STARTED build_fail_flow
    | BUILD_STARTED test_fail_flow
    | BUILD_STARTED deploy_fail_flow

success_flow
    : BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_SUCCESS

build_fail_flow
    : BUILD_FAILED

test_fail_flow
    : BUILD_PASSED TESTS_FAILED

deploy_fail_flow
    : BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_FAILED
```

### Flow Paths

```
BUILD_STARTED ──┬── BUILD_PASSED ──┬── TESTS_PASSED ──┬── DEPLOY_STARTED ──┬── DEPLOY_SUCCESS
                │                  │                   │                    └── DEPLOY_FAILED
                │                  │                   │   (deploy_fail_flow)
                │                  └── TESTS_FAILED    │   (success_flow)
                │                      (test_fail_flow)│
                └── BUILD_FAILED                        │
                    (build_fail_flow)
```

### LALR(1) Conflict Analysis

After `BUILD_STARTED`:
- Next `BUILD_PASSED` → shift (3 continuations)
- Next `BUILD_FAILED` → shift (build_fail_flow, immediately complete)

After `BUILD_STARTED BUILD_PASSED`:
- Next `TESTS_PASSED` → shift (2 continuations)
- Next `TESTS_FAILED` → shift (test_fail_flow, immediately complete)

After `BUILD_STARTED BUILD_PASSED TESTS_PASSED`:
- Next `DEPLOY_STARTED` → shift (2 continuations: success or deploy_fail)

After `BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED`:
- Next `DEPLOY_SUCCESS` → shift (success_flow)
- Next `DEPLOY_FAILED` → shift (deploy_fail_flow)

At each branching point, the next token uniquely determines the path.

**No LALR(1) conflicts.**

### Intermediate Accepting Prefix Check

The four complete phrases are:
1. `BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_SUCCESS`
2. `BUILD_STARTED BUILD_FAILED`
3. `BUILD_STARTED BUILD_PASSED TESTS_FAILED`
4. `BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_FAILED`

No strict prefix of phrase 1 is phrase 2, 3, or 4. No strict prefix of any longer phrase is itself a complete phrase under a different production. Specifically:
- `BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED` — not complete (missing final token)
- `BUILD_STARTED BUILD_PASSED TESTS_PASSED` — not complete (missing `DEPLOY_STARTED` and final)
- `BUILD_STARTED BUILD_PASSED` — not complete

**No spurious intermediate accepting prefixes.**

### Attribute Types

**`PipEventData`** (terminal semantic value):
```c
typedef struct PipEventData {
    char      pipeline_id[64];
    long long ts;
} PipEventData;
```

**`PipelineAttrs`** (synthesised attribute of all nonterminals):
```c
typedef struct PipelineAttrs {
    char      pipeline_id[64];
    long long start_ts;
    long long end_ts;
    int       build_ok;           /* 1 if BUILD_PASSED */
    int       tests_ok;           /* 1 if TESTS_PASSED */
    int       deployed;           /* 1 if DEPLOY_SUCCESS */
    int       build_failed;       /* 1 if BUILD_FAILED */
    int       tests_failed;       /* 1 if TESTS_FAILED */
    int       deploy_failed;      /* 1 if DEPLOY_FAILED */
    char      final_status[32];   /* "DEPLOYED" | "BUILD_FAILED" | "TESTS_FAILED" | "DEPLOY_FAILED" */
    double    duration_seconds;   /* end_ts - start_ts, in seconds */
    int       sla_breached;       /* 1 if duration_seconds > 600.0 */
} PipelineAttrs;
```

**`PipelineStats`** (session-wide aggregate):
```c
typedef struct PipelineStats {
    int       total_pipelines;
    int       deployed;
    int       build_failures;
    int       test_failures;
    int       deploy_failures;
    int       sla_breaches;
    long long total_duration_ms;
    char      last_pipeline_id[64];
    char      last_status[32];
    double    last_duration_seconds;
    int       last_sla_breached;
} PipelineStats;
```

**`PipCtx`** (parser context):
```c
typedef struct PipCtx {
    int           suppress_output;
    PipelineAttrs latest_pipeline;
} PipCtx;
```

### Example Snapshot JSON

```json
{
  "totalPipelines": 4,
  "deployed": 2,
  "buildFailures": 1,
  "testFailures": 1,
  "deployFailures": 0,
  "slaBreaches": 0,
  "totalDurationMs": 124000,
  "lastPipelineId": "PIPE-0004",
  "lastStatus": "DEPLOYED",
  "lastDurationSeconds": 42.500,
  "lastSlaBreached": false
}
```

---

## Cross-Grammar Comparison

| Property | order | tx | pipeline |
|---|---|---|---|
| Bison prefix | `mon` | `tx` | `pip` |
| Parser state type | `monpstate` | `txpstate` | `pippstate` |
| Token count | 8 | 5 | 8 |
| Production count | 6 | 6 | 6 |
| Happy-path length | 5 tokens | 3 tokens | 5 tokens |
| SLA threshold | 120 s | 30 s | 600 s |
| Outcome count | 3 | 3 | 4 |
| Benchmark throughput | ~210K ev/s | ~190K ev/s | ~210K ev/s |
| Snapshot latency | ~4.6 µs | ~4.6 µs | ~4.5 µs |
| Overhead ratio | ~0.96x | ~0.88x | ~0.96x |

### Why the tx Throughput Is Lower

The `tx` grammar processes only 3 events per phrase (vs. 5 for order and pipeline). With fewer tokens per phrase, more of the total time is spent on session-level overhead (hash map lookup, `stream_grammar_push_event` function call setup) relative to the actual LALR push time. This overhead is roughly constant per phrase regardless of phrase length, so shorter phrases have proportionally higher overhead and lower raw event throughput.

The **snapshot rate** (phrases/sec) for `tx` is highest (63K/s) precisely because phrases are shorter — the same wall-clock time completes more phrases.

---

## Adding a Fourth Grammar

The system is designed for grammar substitution. To add a new grammar:

1. Design the grammar so each path ends with a unique final token not shared by other paths or intermediate positions (no spurious accepting prefixes).
2. Choose a unique `api.prefix` (e.g., `http`, `iot`, `inv`).
3. Write the `.y` file following the structural pattern above.
4. Write a `*_plugin.c` implementing the `stream_grammar_*` interface.
5. Add Bison and compilation steps to `build.bat` or the PowerShell build script.

See [`PLUGIN_INTERFACE.md`](PLUGIN_INTERFACE.md) for the complete step-by-step tutorial.
