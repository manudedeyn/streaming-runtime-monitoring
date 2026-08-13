# Speculative Parsing: The Custom Bison Extension

## Overview

The core technical contribution of this system is extending GNU Bison's LALR(1) push-parser skeleton with **speculative prefix checking**: after each token is shifted, the runtime non-destructively tests whether the current parse prefix forms a complete, reducible phrase. If it does, the synthesised attributes for that phrase are captured and exposed to the caller.

This document describes:
1. How the standard Bison push-parser works
2. The three functions added to the skeleton
3. Exactly where inside `yypush_parse` the check is injected
4. The snapshot timing problem that arises from the injection point
5. The correct solution and why it works

---

## 1. Standard GNU Bison Push-Parser Recap

GNU Bison with `%define api.push-pull push` generates an LALR(1) parser in **push mode**: rather than calling `yylex()` internally, the caller drives the parser by invoking `yypush_parse` once per token.

```c
// Allocate parser state
yypstate *ps = yypstate_new();

// Feed tokens one at a time
int rc;
do {
    int token   = get_next_token();
    YYSTYPE val = get_token_value();
    rc = yypush_parse(ps, token, &val, &loc, ctx);
} while (rc == YYPUSH_MORE);

// rc == 0  → accepted (phrase complete)
// rc == 1  → syntax error (unrecoverable)
yypstate_delete(ps);
```

The `yypstate` struct holds three parallel stacks:
- **State stack** (`yyssp`): LALR state integers, one per open production
- **Value stack** (`yyvsp`): `YYSTYPE` semantic values, one per open symbol
- **Location stack** (`yylsp`): source location tracking

For a streaming monitor, the parser must live in the `YYPUSH_MORE` state indefinitely. It can never receive a real EOF token, because the stream never terminates. The challenge is detecting when the current prefix could be completed by EOF — without actually sending EOF to the live parser.

---

## 2. The Three Custom Extensions

The custom build (v3.8.2.64-8034-modified) adds three new entry points to the generated C file. Their prototypes appear in the generated `*.tab.h`.

### 2.1 `yypstate_clone`

```c
yypstate *yypstate_clone(yypstate *yyps_orig);
```

Performs a **deep copy** of a `yypstate`, duplicating all three stacks (state, value, location) and all internal bookkeeping fields. The clone is a fully independent parser state that can be driven to completion without affecting the original.

Implementation notes:
- The stack buffers are allocated on the heap; the clone allocates new buffers of the same capacity and `memcpy`s the contents.
- The current stack pointer positions (`yyssp`, `yyvsp`, `yylsp`) are recalculated as offsets into the new buffers.
- The lookahead token and its value are copied.
- The prefix callback pointer is **not** copied into the clone — the clone runs without triggering further callbacks.

### 2.2 `yy_check_valid_prefix`

```c
static yypstate *
yy_check_valid_prefix(yypstate *yyps_orig, void *ctx)
```

This is the speculative check. It:
1. Calls `yypstate_clone(yyps_orig)` to create a copy of the current parser state.
2. Calls `yypush_parse(clone, 0, &yyeof_val, NULL, ctx)` — pushes the end-of-input token (`YYEOF = 0`) to the clone.
3. If the clone returns `0` (accepted), returns the completed clone (caller must `yypstate_delete` it).
4. If the clone returns `1` (syntax error) or `YYPUSH_MORE`, deletes the clone and returns `NULL`.

The clone accepting EOF means: **the current token sequence forms a valid complete phrase** — it can be reduced all the way to the start symbol. The clone may execute grammar actions during its reductions, which has implications discussed in Section 4.

```c
static yypstate *
yy_check_valid_prefix(yypstate *yyps_orig, void *ctx) {
    yypstate *yyps_clone = yypstate_clone(yyps_orig);

    YYSTYPE yylval_eof;
    memset(&yylval_eof, 0, sizeof(yylval_eof));

    int yyresult = yypush_parse(yyps_clone, 0, &yylval_eof, NULL, ctx);

    if (yyresult == 0)
        return yyps_clone;   /* accepted: valid phrase boundary */

    yypstate_delete(yyps_clone);
    return NULL;
}
```

### 2.3 `yypstate_set_prefix_callback`

```c
void yypstate_set_prefix_callback(yypstate *ps, yyprefix_callback_t cb);
```

Registers a callback function on the live parser state. The callback type is:

```c
typedef int (*yyprefix_callback_t)(
    yypstate      *live,      // the live (original) parser state
    yypstate      *completed, // the clone that just accepted
    YYSTYPE const *result     // top of the clone's value stack after reductions
);
```

The callback returns `0` to continue normally, or non-zero to cause `yypush_parse` to abort (return `YYABORT`). In this implementation the callback always returns `0`.

---

## 3. Injection Point Inside `yypush_parse`

The speculative check is inserted at a specific point within the generated `yypush_parse` function. Understanding exactly where requires tracing the shift operation:

```c
/* Standard Bison shift sequence (pseudocode, with line labels) */

yystate = yyn;           /* (A) new state computed from GOTO table */

*++yyvsp = yylval;       /* (B) pushed token value onto value stack → depth now N */
*++yylsp = yylloc;       /* (C) pushed location */
yychar   = YYEMPTY;      /* (D) lookahead consumed */

/* ------ INJECTION POINT ------ */
if (yyps->yyprefix_callback) {
    yypstate *completed = yy_check_valid_prefix(yyps, ctx);
    if (completed) {
        int r = yyps->yyprefix_callback(yyps, completed,
                    &yy_pstate_value_stack_top(completed));
        yypstate_delete(completed);
        if (r != 0) YYABORT;
    }
}
/* ----------------------------- */

goto yynewstate;         /* (E) *++yyssp = yystate → state stack depth now N */
```

**Critical observation:** At the injection point (between D and E):
- Value stack depth: **N** (already incremented at B)
- State stack depth: **N - 1** (NOT yet incremented — that happens at E)

This one-element discrepancy between the two stacks has profound consequences.

---

## 4. The Snapshot Timing Problem

### 4.1 The Naive Approach

The obvious implementation reads attribute values from the clone directly inside the callback:

```c
static int on_valid_prefix(yypstate *ps, yypstate *completed, YYSTYPE const *result) {
    // WRONG: clone has inconsistent stacks at this point
    OrderAttrs *attrs = &result->order;
    capture_snapshot(attrs);   // produces incorrect values
    return 0;
}
```

In testing, this produced stale or incorrect attribute values. The root cause is the stack inconsistency at the injection point.

### 4.2 What the Clone Inherits

`yypstate_clone` copies the parser state as-it-exists at the injection point. The clone therefore starts with:
- Value stack depth: N
- State stack depth: N - 1

These are now permanently out of sync in the clone. When `yy_check_valid_prefix` calls `yypush_parse(clone, YYEOF, ...)`, the clone attempts to reduce. But LALR reductions use the **state stack** to determine GOTO states — the "where do we go after reducing this nonterminal" table entry depends on the state that was on top of the stack before the reduction consumed its symbols.

With the state stack one entry short, the GOTO lookup uses a wrong predecessor state. The clone reduces to the start symbol successfully (it does accept — the clone-accept is what we use to *detect* the valid prefix), but the attribute values it computes during those reductions are based on incorrect GOTO states. Specifically, the value stack entries that the clone's reduction pops are off by one position, leading to reading the wrong semantic values from `$1`, `$2`, etc. in the grammar actions.

### 4.3 Why the Live Parser Is Correct

After `yypush_parse` returns (back in the plugin's `stream_grammar_push_event`), the live parser has:
1. Executed `goto yynewstate` (step E above) — the state stack is now depth N, consistent with the value stack
2. Performed all **default reductions** that the LALR table calls for after the shift — these reductions use the correct, consistent stacks
3. Written the fully-computed `OrderAttrs` to `ctx->latest_order` via the grammar action in the `order` production

The key insight: **the grammar action that writes `ctx->latest_order` executes during the live parser's default reductions after the shift**, not during the clone's reductions. The live parser's reductions are always correct because the state and value stacks are fully consistent by the time `goto yynewstate` completes.

### 4.4 The Correct Solution: Deferred Capture

The speculative callback is used **only to set a flag**. Attribute values are read **after `monpush_parse` returns**.

```c
/* Inside stream_grammar_push_event() in mon_plugin.c */

static __declspec(thread) int g_snapshot_updated = 0;

static int on_valid_prefix(monpstate *ps, monpstate *completed, MONSTYPE const *result) {
    (void)ps; (void)completed; (void)result;
    g_snapshot_updated = 1;   // ONLY set a flag — do not read values here
    return 0;
}

int stream_grammar_push_event(...) {
    /* ... build token, value, loc ... */

    monpstate_set_prefix_callback((monpstate *)ps, on_valid_prefix);
    g_snapshot_updated = 0;
    mctx->suppress_output = 1;

    int rc = monpush_parse((monpstate *)ps, token, &val, &loc, ctx);
    //
    // At this point, if g_snapshot_updated == 1:
    //   - The live parser has completed default reductions
    //   - ctx->latest_order contains the fully-reduced OrderAttrs
    //   - All stacks are consistent
    //

    mctx->suppress_output = 0;

    if (rc == 1)            return STREAM_PUSH_REJECT;
    if (g_snapshot_updated) return STREAM_PUSH_SNAPSHOT;
    return STREAM_PUSH_MORE;
}
```

When the caller receives `STREAM_PUSH_SNAPSHOT`, it immediately calls `stream_grammar_merge_result(aggregate, ctx)`, which reads `ctx->latest_order` — the correct, fully-reduced value.

### 4.5 Thread Safety of `g_snapshot_updated`

The flag is declared `__declspec(thread)` (thread-local storage). This means:

- Each OS thread has its own copy of `g_snapshot_updated`.
- Concurrent calls to `stream_grammar_push_event` from different threads (for different subjects, or even different grammar grammars) never see each other's flag.
- The flag is reset to `0` at the beginning of each call, so it cannot carry stale state from a previous call.

In the current deployment, `StreamWorkerService` uses a single background thread, so thread-local storage is not strictly required. It is included as a correctness guarantee if the plugin is ever called from multiple threads simultaneously.

---

## 5. The Speculative Check Cost

The speculative check runs on **every token shift** — not just on the final token of a phrase. For non-final tokens, `yy_check_valid_prefix` clones the state, pushes EOF, the clone issues a syntax error (prefix is not yet a complete phrase), and the clone is deleted. This is the overhead on every non-final push.

For the final token of a phrase, the clone accepts, the callback fires, and the clone is deleted. This is slightly more work: the clone executes its full reduction sequence before being deleted.

The benchmark (see [`BENCHMARK.md`](BENCHMARK.md)) measures both costs:

| Metric | Description |
|---|---|
| `avg_push_us` | Mean time for all `stream_session_push_named` calls |
| `snapshot_push_us` | Mean time for only the snapshot-triggering push (final token) |
| `overhead_ratio` | `snapshot_push_us / avg_push_us` |

Measured results show the overhead ratio is **0.88–0.97x** — the snapshot-triggering push is no slower than (and often slightly faster than) a non-final push. This is explained by the non-final pushes including more LALR table lookups before the clone fails, while the final push's clone succeeds quickly with fewer reductions needed before accept.

---

## 6. Grammar Action Safety During Cloning

When the clone runs `yypush_parse(clone, YYEOF, ...)`, it executes the grammar actions in the reduction rules. These actions write to `ctx->latest_order` (or the equivalent field in other grammars). Because the clone's stacks are inconsistent (depth mismatch), the values written to `ctx->latest_order` during clone reductions are incorrect.

However, this does not matter, because:

1. The plugin reads `ctx->latest_order` only **after `monpush_parse` returns** (not during the callback).
2. After the clone reductions (during `yy_check_valid_prefix`), the live parser's own reductions (in `monpush_parse`) overwrite `ctx->latest_order` with the correct values.
3. The clone is deleted before `yypush_parse` returns to the plugin.

The sequence of writes to `ctx->latest_order`:
```
[clone reductions] → ctx->latest_order = INCORRECT (wrong stack offset)
[clone deleted]
[live default reductions] → ctx->latest_order = CORRECT (consistent stacks)
[monpush_parse returns]
[plugin reads ctx->latest_order] → correct value
```

The incorrect write from the clone is harmlessly overwritten before anyone reads the field.

---

## 7. Why Not Inject After `goto yynewstate`?

A natural question: why not inject the speculative check *after* `goto yynewstate` (step E), at which point both stacks would be consistent?

The problem is that `goto yynewstate` leads into the reduction loop, which immediately evaluates the next `yydefact[yystate]` entry. By the time control returns to a point where a callback could be called, default reductions have already executed — but the *next* token has not been shifted yet. This means the check would fire after default reductions for the *previous* token, which gives a one-token-late detection.

For the thesis system, one-token-late detection would mean: the snapshot fires on the *next* event after the phrase completes, not on the phrase-completing event itself. The attribute values in `ctx->latest_order` would still be correct (they were written by the phrase-completing event's reductions), but the timing is off: the caller sees `STREAM_PUSH_SNAPSHOT` one event too late.

The current injection point (before `goto yynewstate`) gives **immediate detection** on the exact token that completes the phrase. The inconsistency it introduces is handled by the deferred-capture solution described in Section 4.4.

---

## 8. Relationship to Valid-Prefix Parsing Theory

The concept being implemented corresponds to the formal notion of a **valid prefix** in the theory of LR parsing. Formally, for a grammar G, a string `w` over the terminal alphabet is a *valid prefix* of G if:

```
∃ w' such that  w · w' ∈ L(G)
```

where `L(G)` is the language of the grammar. Equivalently, `w` is a valid prefix if and only if the LR(1) automaton does not enter an error state after processing all symbols of `w`.

A stronger condition, which is what the speculative check actually tests, is that `w` forms a **complete phrase** — i.e., `w ∈ L(G)` (equivalently, `w · ε ∈ L(G)` with `ε` being the empty extension). This is the condition that EOF is a valid lookahead for the current LALR state, which is exactly what `yy_check_valid_prefix` tests by pushing `YYEOF`.

Not every valid prefix of G is a complete phrase. For example, in the order grammar, after `ORDER_CREATED PAYMENT_AUTHORIZED`, the prefix is valid (the parser is not in an error state) but not complete (EOF would cause a syntax error). Only after `ORDER_CREATED PAYMENT_AUTHORIZED INVENTORY_RESERVED SHIPMENT_CREATED ORDER_COMPLETED` is the prefix complete and EOF acceptable.

The speculative check is therefore testing the stronger, phrase-complete condition on every shift. This is sound: if the check fires, the prefix is guaranteed to be a complete phrase reducible to the start symbol, and the attribute values computed by that reduction are the correct, fully-determined synthesised attributes for the phrase.
