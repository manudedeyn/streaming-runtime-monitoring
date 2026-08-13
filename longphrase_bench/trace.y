/*
 * trace.y — distributed-trace monitoring grammar (long-phrase case study).
 *
 * One subject = one distributed request trace. A trace opens with the root
 * span (TRACE_START), carries a long run of child-span completion events
 * (SPAN_OK / SPAN_ERROR), and closes when the root span ends (TRACE_END).
 * The trace length N (= 2 + number of child spans) is chosen at RUNTIME by
 * the driver, so one generated parser covers the whole length sweep. Real
 * microservice traces routinely contain tens to hundreds of spans, which is
 * exactly the regime in which buffer-and-reparse becomes quadratic and the
 * speculative-clone parser's constant per-event cost is necessary.
 *
 * Attributes (synthesised, single pass): span count, error count, the worst
 * single-span latency (a critical-path proxy), the end-to-end duration, and
 * an SLA verdict (duration over threshold, or any errored span).
 *
 * Why this shape (and not a plain linear chain):
 *   `spans` is LEFT-RECURSIVE, so every span event reduces immediately and
 *   the parse stack stays at depth ~2 regardless of trace length. The
 *   speculative clone therefore deep-copies an O(1) stack on every event:
 *   incremental detection is O(1) per event, O(N) per trace. Stock Bison has
 *   no boundary primitive, so it must buffer-and-reparse: O(k) per event,
 *   O(N^2) per trace. That asymptotic gap is the point of the case study.
 *
 * Prefix-free: a complete trace ends in TRACE_END, a terminal that appears
 * nowhere else, so the speculative EOF probe only accepts at the true
 * phrase boundary.
 *
 * Generated two ways (same grammar, same tables):
 *   - incremental : bison -S clean-bison/data/skeletons/yacc.c   (clone hook)
 *   - stock       : bison                                        (default skeleton)
 */

%code requires {

typedef struct TrEvent {
    long long ts;
    long      latency_ms;   /* per-span latency (child spans)        */
    int       is_error;     /* 1 for SPAN_ERROR                      */
} TrEvent;

typedef struct TrAttrs {
    char      trace_id[64];
    long long start_ts;
    long long end_ts;
    int       n_spans;        /* number of child spans               */
    int       n_errors;       /* number of errored child spans       */
    long      max_span_ms;    /* worst single-span latency           */
    double    duration_ms;    /* end_ts - start_ts                   */
    int       sla_breached;   /* duration over threshold OR any error*/
    int       complete;
} TrAttrs;

typedef struct TrCtx {
    int     suppress_output;
    TrAttrs latest;   /* written by the trace action; read after push */
} TrCtx;

typedef struct TRLTYPE TRLTYPE;
void trerror(TRLTYPE *locp, void *ctx, const char *msg);

}

%code {
#include <stdio.h>
#include <string.h>

/* Trace SLA threshold: 2000 ms end-to-end. */
#define TRACE_SLA_MS 2000.0

void trerror(TRLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((TrCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "trace parse error: %s\n", msg);
}
}

%define api.pure   full
%define api.push-pull push
%define api.prefix {tr}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

%union {
    TrEvent event;
    TrAttrs attrs;
}

%token <event> TRACE_START
%token <event> SPAN_OK
%token <event> SPAN_ERROR
%token <event> TRACE_END

%type <attrs> trace spans
%type <event> span

%start trace

%%

trace
    : TRACE_START spans TRACE_END
      {
          $$ = $2;
          $$.start_ts     = $1.ts;
          $$.end_ts       = $3.ts;
          $$.duration_ms  = (double)($3.ts - $1.ts);
          $$.sla_breached = ($$.duration_ms > TRACE_SLA_MS || $$.n_errors > 0) ? 1 : 0;
          $$.complete     = 1;
          if (ctx) ((TrCtx *)ctx)->latest = $$;
      }
    ;

spans
    : span
      {
          memset(&$$, 0, sizeof($$));
          $$.n_spans     = 1;
          $$.n_errors    = $1.is_error ? 1 : 0;
          $$.max_span_ms = $1.latency_ms;
      }
    | spans span
      {
          $$ = $1;
          $$.n_spans  += 1;
          $$.n_errors += $2.is_error ? 1 : 0;
          if ($2.latency_ms > $$.max_span_ms) $$.max_span_ms = $2.latency_ms;
      }
    ;

span
    : SPAN_OK     { $$ = $1; }
    | SPAN_ERROR  { $$ = $1; }
    ;

%%
