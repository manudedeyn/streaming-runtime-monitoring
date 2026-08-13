# Project Summary & ANTLR Comparison Plan

## 1. What this project does (in short)

This is a proof-of-concept for **incremental synthesised-attribute evaluation over an
unbounded event stream**, built by extending **GNU Bison 3.8.2**.

The problem: standard parser generators assume a *finite* input. To get an attribute
value you must feed the whole input and reach EOF. For a live, never-ending event log
(orders, payments, CI/CD runs) that means either buffering forever or replaying the
stream — neither works for real-time monitoring.

The approach: a custom Bison build adds three primitives to the `yacc.c` push-parser
skeleton —

- `yypstate_clone()` — deep-copies the parser's value/state/location stacks,
- `yy_check_valid_prefix()` — speculatively pushes EOF into the *clone* to test whether
  the tokens seen so far form a complete sentence,
- `yypstate_set_prefix_callback()` — fires a callback when the clone accepts.

After every real token shift, the runtime asks a throwaway clone "if the stream ended
*now*, would this be a valid phrase?". If yes, the callback captures the fully-reduced
synthesised attributes (the phrase's KPI/SLA result) **without disturbing the live
parser**, which keeps running for the next phrase. No buffering, no replay, no EOF
required.

Around this sits a grammar-agnostic C runtime:

- **[stream_monitor.c](src/stream_monitor.c)** — per-subject session map (one Bison push-parser
  instance per order/transaction/pipeline so concurrent subjects never collide in the
  LALR state machine), event routing, aggregate stats.
- **`*_plugin.c`** — one plugin per grammar (event-name → token lookup, attribute merge,
  JSON snapshot).
- **External ABI** ([stream_monitor_api.h](include/stream_monitor_api.h)) is grammar-independent and
  is consumed by a **.NET / Azure Functions** host ([dotnet/](dotnet/)) via P/Invoke.

### Headline results (`Thesis/results/`)
- **~200K–217K events/sec**, single thread.
- Speculative phrase-boundary check costs only **0.96×–1.06×** a normal token push —
  i.e. detecting completion is essentially free.
- 21-event pipeline: 217K events/sec, ~6.6 MB peak working set across 20K concurrent
  subjects (~67 KB/subject).
- Correctness validated against a batch oracle ([oracle_diff.c](src/oracle_diff.c)) and a
  robustness suite ([robustness_test.c](src/robustness_test.c)).

### Scope / constraints
- **Synthesised (bottom-up) attributes only**, on **conflict-free LALR(1)** grammars
  with **prefix-free** phrase languages (no complete phrase is a prefix of another —
  this is what guarantees the speculative callback never fires prematurely). Full
  L-attributed (inherited + synthesised) evaluation is future work.

---

## 2. Grammars used in the experiments

All four live in [grammar/](grammar/). Each models one *subject lifecycle* as a small,
conflict-free, prefix-free LALR(1) language; the action on the start symbol computes the
synthesised attributes (final status, duration, SLA breach).

### 2.1 `mon.y` — E-commerce order lifecycle ([grammar/mon.y](grammar/mon.y))
8 tokens, 3 flows. SLA threshold **120 s**.

```
order : ORDER_CREATED success_flow
      | ORDER_CREATED payment_failure_flow
      | ORDER_CREATED inventory_failure_flow

success_flow           : PAYMENT_AUTHORIZED INVENTORY_RESERVED SHIPMENT_CREATED ORDER_COMPLETED
payment_failure_flow   : PAYMENT_FAILED ORDER_CANCELLED
inventory_failure_flow : PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE ORDER_CANCELLED
```
Synthesised attrs: `order_id, created_ts, final_ts, success/payment_failure/inventory_failure/cancelled, final_status, duration_seconds, sla_breached`.

### 2.2 `tx.y` — Payment transaction lifecycle ([grammar/tx.y](grammar/tx.y))
5 tokens, 3 flows. SLA threshold **30 s**.

```
transaction : TX_INITIATED TX_AUTHORIZED TX_SETTLED     (settled)
            | TX_INITIATED TX_DECLINED                   (declined)
            | TX_INITIATED TX_AUTHORIZED TX_REVERSED     (reversed)
```
Synthesised attrs: `tx_id, initiated_ts, final_ts, authorized/settled/declined/reversed, final_status, duration_seconds, sla_breached`.

### 2.3 `pipeline.y` — CI/CD pipeline, basic ([grammar/pipeline.y](grammar/pipeline.y))
8 tokens, 4 flows. SLA threshold **600 s**.

```
pipeline : BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_SUCCESS  (deployed)
         | BUILD_STARTED BUILD_FAILED                                             (build fail)
         | BUILD_STARTED BUILD_PASSED TESTS_FAILED                                (test fail)
         | BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_FAILED   (deploy fail)
```
Each branch disambiguates on the token right after `BUILD_STARTED` / `TESTS_*` / `DEPLOY_*`.

### 2.4 `pipeline_full.y` — CI/CD pipeline, extended ([grammar/pipeline_full.y](grammar/pipeline_full.y))
23 tokens, 3 outcomes, 2 branch points, long phrases. SLA threshold **1800 s**.

Shared prefix (6 events): `BUILD_STARTED CHECKOUT_STARTED CHECKOUT_COMPLETED DEPS_INSTALL_STARTED DEPS_INSTALL_COMPLETED COMPILE_STARTED`.

```
pipeline_full  : <shared prefix> after_compile
after_compile  : COMPILE_FAILED                                  (7 events  → COMPILE_FAILED)
               | COMPILE_COMPLETED test_to_deploy
test_to_deploy : UNIT_TESTS_* INTEGRATION_TESTS_* LINT_* SECURITY_SCAN_* ARTIFACT_BUILD_* DEPLOY_STARTED after_deploy
after_deploy   : DEPLOY_FAILED                                   (19 events → DEPLOY_FAILED)
               | DEPLOY_COMPLETED SMOKE_TEST_STARTED SMOKE_TEST_COMPLETED  (21 events → DEPLOYED)
```
This grammar stresses **long phrases** (up to 21 events) and **deferred branch points**,
exercising the clone cost on bigger parser stacks.

### Why these properties matter
- **Conflict-free LALR(1)** → deterministic single-lookahead parse, no shift/reduce
  ambiguity.
- **Prefix-free** → no proper prefix of one accepting flow equals a complete sentence of
  another, so the speculative EOF check is unambiguous and the callback only fires at a
  true phrase boundary. (Each flow ends in a terminal unique to its final position, e.g.
  `COMPILE_FAILED`, `DEPLOY_FAILED`, `SMOKE_TEST_COMPLETED`.)

---

## 3. Next step: replicate with ANTLR and compare

Goal: implement the **same four lifecycles** and the **same streaming/incremental
behaviour** on top of **ANTLR4**, then benchmark head-to-head against the custom-Bison
implementation.

### 3.1 Key architectural difference to plan around
ANTLR4 generates **ALL(*) (top-down, adaptive LL)** parsers, not LALR(1) bottom-up, and
its standard runtime is **batch-oriented** (`CharStream`/`TokenStream` → tree). There is
no built-in "speculative EOF on a cloned state" primitive. So the comparison must decide
*how* ANTLR achieves the same incremental phrase detection. Candidate strategies:

1. **Buffer-and-reparse baseline** — accumulate tokens per subject, re-run the parser
   after each event, catch the success/failure. Simplest; this is the apples-to-apples
   analogue of the existing `bench_*_stream_baseline.c` "buffer-and-retry" baselines and
   will show ANTLR's cost *without* an incremental trick.
2. **Hand-driven incremental / error-recovery approach** — use ANTLR's
   `BailErrorStrategy` + per-token feed, or a custom `ANTLRInputStream` that lets you
   probe "is this a complete phrase yet?". Closer in spirit to the speculative clone, but
   ANTLR doesn't expose parser-state cloning, so this is the hard/interesting part.
3. **Parser combinator / manual approach in the same host** — to isolate "is the win from
   the algorithm or from C-vs-Java?".

Decide and document which strategy is the "fair" comparison before benchmarking.

### 3.2 What to keep identical for a fair comparison
- **Same grammars** (orders, tx, pipeline, pipeline_full) — same flows, same tokens.
- **Same event workloads** — reuse the synthetic generators / event counts from the
  Bison benchmarks (100K events for order, 420K for pipeline_full, etc.).
- **Same metrics** — throughput (events/sec), per-event push latency, phrase-detection
  latency, peak working set / per-subject memory, and the cost of the
  "is-this-a-complete-phrase" check relative to a plain token feed.
- **Same correctness oracle** — diff ANTLR's per-phrase attributes against the existing
  batch oracle.

### 3.3 Expected / interesting findings to look for
- Bison (C, LALR(1), free speculative check) is expected to be faster per event; the
  question is *how much*, and whether ANTLR's buffer-and-reparse cost grows with phrase
  length (it likely does — re-parsing a 21-event `pipeline_full` phrase on every event is
  O(n²) work over the phrase).
- Memory per concurrent subject (Bison clones a small stack; ANTLR may need to retain
  token buffers or whole subtrees).
- Developer ergonomics: ANTLR grammars + actions vs. the custom-Bison primitives.

### 3.4 Concrete first tasks
- [ ] Decide host language for ANTLR (Java is the reference target; C# would let it drop
      into the existing .NET host for a closer comparison).
- [ ] Port the four `.y` grammars to ANTLR `.g4` (lexer tokens are trivial — events are
      already discrete named tokens, no real lexing needed).
- [ ] Pick & implement the incremental strategy (§3.1).
- [ ] Reuse/port the event generators and the metric harness so numbers line up with
      `Thesis/results/`.
- [ ] Add an `antlr` results section mirroring `bench_*.txt` and write up the comparison
      chapter in the thesis.
