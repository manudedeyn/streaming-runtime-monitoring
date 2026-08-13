/*
 * mon.y — Single-subject order grammar with per-order attribute evaluation.
 *
 * Start symbol: order (parses exactly ONE subject's lifecycle events)
 *
 * Each monitored subject (e.g. one order) gets its own independent parser
 * instance in the DLL.  The DLL (stream_monitor.c) maintains a per-subject
 * session map and merges completed OrderAttrs into an aggregate LogStats.
 * This allows events from different subjects to be pushed concurrently
 * without conflicting in the LALR state machine.
 *
 * The custom Bison build (v3.8.2.64-8034-modified) adds yypstate_clone,
 * yy_check_valid_prefix, and yypstate_set_prefix_callback to the yacc.c
 * skeleton.  After each token shift, the runtime speculatively pushes EOF
 * to a clone; if the clone accepts, the registered callback fires and the
 * DLL captures the completed OrderAttrs from ctx.latest_order.
 *
 * Grammar structure:
 *   order : ORDER_CREATED success_flow
 *         | ORDER_CREATED payment_failure_flow
 *         | ORDER_CREATED inventory_failure_flow
 *
 *   success_flow           : PAYMENT_AUTHORIZED INVENTORY_RESERVED
 *                            SHIPMENT_CREATED ORDER_COMPLETED
 *   payment_failure_flow   : PAYMENT_FAILED ORDER_CANCELLED
 *   inventory_failure_flow : PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE
 *                            ORDER_CANCELLED
 */

/* ── Type definitions emitted into the generated header ────────────── */
%code requires {

/* Aggregate KPI snapshot — computed by the DLL across all subjects. */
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
    int       _pad;
} LogStats;

/* Per-order attributes — the value produced when one order is fully parsed. */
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
    int       _pad;
} OrderAttrs;

typedef struct EventData {
    char      order_id[64];
    long long ts;
} EventData;

/* Parser context — passed through %parse-param / monerror.
   latest_order is written by every order-rule action and read by the
   speculative callback in stream_monitor.c after monpush_parse returns. */
typedef struct MonCtx {
    int        suppress_output;
    OrderAttrs latest_order;   /* written when a complete order is recognised */
} MonCtx;

typedef struct MONLTYPE MONLTYPE;
void monerror(MONLTYPE *locp, void *ctx, const char *msg);

} /* end %code requires */

/* ── Implementation helpers (emitted into .c only) ──────────────────── */
%code {

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void init_order_attrs(OrderAttrs *a) {
    memset(a, 0, sizeof(*a));
    strcpy(a->final_status, "IN_PROGRESS");
}

static void finalize_order(OrderAttrs *a) {
    if (a->created_ts > 0 && a->final_ts > 0) {
        a->duration_seconds = (double)(a->final_ts - a->created_ts) / 1000.0;
        a->sla_breached     = (a->duration_seconds > 120.0) ? 1 : 0;
    }
}

void monerror(MONLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((MonCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "order parse error: %s\n", msg);
}

} /* end %code */

/* ── Parser configuration ───────────────────────────────────────────── */
%define api.pure   full
%define api.push-pull push
%define api.prefix {mon}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

/* ── Semantic value union ───────────────────────────────────────────── */
%union {
    EventData  event;
    OrderAttrs order;
}

/* ── Tokens ─────────────────────────────────────────────────────────── */
%token <event> ORDER_CREATED
%token <event> PAYMENT_AUTHORIZED
%token <event> PAYMENT_FAILED
%token <event> INVENTORY_RESERVED
%token <event> INVENTORY_UNAVAILABLE
%token <event> SHIPMENT_CREATED
%token <event> ORDER_COMPLETED
%token <event> ORDER_CANCELLED

/* ── Nonterminal types ──────────────────────────────────────────────── */
%type <order> order
%type <order> success_flow
%type <order> payment_failure_flow
%type <order> inventory_failure_flow

%start order

%%

/*
 * order — parses one complete subject lifecycle.
 *
 * The speculative callback fires after the last terminal in each flow
 * (ORDER_COMPLETED or ORDER_CANCELLED) when the clone can reduce to
 * 'order' by pushing EOF.  The DLL reads ctx->latest_order after
 * monpush_parse returns to capture the completed attributes.
 */
order
    : ORDER_CREATED success_flow
      {
          $$ = $2;
          strncpy($$.order_id, $1.order_id, sizeof($$.order_id) - 1);
          $$.created_ts = $1.ts;
          finalize_order(&$$);
          if (ctx) ((MonCtx *)ctx)->latest_order = $$;
      }
    | ORDER_CREATED payment_failure_flow
      {
          $$ = $2;
          strncpy($$.order_id, $1.order_id, sizeof($$.order_id) - 1);
          $$.created_ts = $1.ts;
          finalize_order(&$$);
          if (ctx) ((MonCtx *)ctx)->latest_order = $$;
      }
    | ORDER_CREATED inventory_failure_flow
      {
          $$ = $2;
          strncpy($$.order_id, $1.order_id, sizeof($$.order_id) - 1);
          $$.created_ts = $1.ts;
          finalize_order(&$$);
          if (ctx) ((MonCtx *)ctx)->latest_order = $$;
      }
    ;

success_flow
    : PAYMENT_AUTHORIZED INVENTORY_RESERVED SHIPMENT_CREATED ORDER_COMPLETED
      {
          init_order_attrs(&$$);
          $$.final_ts  = $4.ts;
          $$.success   = 1;
          strcpy($$.final_status, "COMPLETED");
      }
    ;

payment_failure_flow
    : PAYMENT_FAILED ORDER_CANCELLED
      {
          init_order_attrs(&$$);
          $$.final_ts        = $2.ts;
          $$.payment_failure = 1;
          $$.cancelled       = 1;
          strcpy($$.final_status, "CANCELLED");
      }
    ;

inventory_failure_flow
    : PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE ORDER_CANCELLED
      {
          init_order_attrs(&$$);
          $$.final_ts          = $3.ts;
          $$.inventory_failure = 1;
          $$.cancelled         = 1;
          strcpy($$.final_status, "CANCELLED");
      }
    ;

%%
