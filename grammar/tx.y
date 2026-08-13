/*
 * tx.y — Payment transaction lifecycle grammar.
 *
 * Start symbol: transaction (parses exactly ONE payment transaction lifecycle)
 *
 * Three flows:
 *   settled_flow  : TX_AUTHORIZED TX_SETTLED
 *   declined_flow : TX_DECLINED
 *   reversed_flow : TX_AUTHORIZED TX_REVERSED   (voided after authorisation)
 *
 * Grammar structure (no LALR conflicts — each path is distinguished by the
 * token immediately after TX_INITIATED):
 *   transaction : TX_INITIATED TX_AUTHORIZED TX_SETTLED    (settled)
 *               | TX_INITIATED TX_DECLINED                  (declined)
 *               | TX_INITIATED TX_AUTHORIZED TX_REVERSED    (reversed)
 *
 * SLA threshold: 30 seconds from TX_INITIATED to final event.
 *
 * Attributes computed per phrase (TxAttrs):
 *   tx_id, initiated_ts, final_ts, authorized, settled, declined, reversed,
 *   final_status, duration_seconds, sla_breached
 *
 * Aggregate across phrases (TxStats):
 *   total_transactions, settled, declined, reversed, sla_breaches,
 *   total_duration_ms, last_tx_id, last_status, last_duration_seconds
 */

/* ── Type definitions emitted into the generated header ─────────────── */
%code requires {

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
    int       _pad;
} TxStats;

typedef struct TxAttrs {
    char      tx_id[64];
    long long initiated_ts;
    long long final_ts;
    int       authorized;
    int       settled;
    int       declined;
    int       reversed;
    char      final_status[32];
    double    duration_seconds;
    int       sla_breached;
    int       _pad;
} TxAttrs;

typedef struct TxEventData {
    char      tx_id[64];
    long long ts;
} TxEventData;

typedef struct TxCtx {
    int     suppress_output;
    TxAttrs latest_tx;
} TxCtx;

typedef struct TXLTYPE TXLTYPE;
void txerror(TXLTYPE *locp, void *ctx, const char *msg);

} /* end %code requires */

/* ── Implementation helpers ─────────────────────────────────────────── */
%code {

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void init_tx_attrs(TxAttrs *a) {
    memset(a, 0, sizeof(*a));
    strcpy(a->final_status, "IN_PROGRESS");
}

static void finalize_tx(TxAttrs *a) {
    if (a->initiated_ts > 0 && a->final_ts > 0) {
        a->duration_seconds = (double)(a->final_ts - a->initiated_ts) / 1000.0;
        a->sla_breached     = (a->duration_seconds > 30.0) ? 1 : 0;
    }
}

void txerror(TXLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((TxCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "tx parse error: %s\n", msg);
}

} /* end %code */

/* ── Parser configuration ───────────────────────────────────────────── */
%define api.pure   full
%define api.push-pull push
%define api.prefix {tx}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

/* ── Semantic value union ───────────────────────────────────────────── */
%union {
    TxEventData event;
    TxAttrs     tx;
}

/* ── Tokens ─────────────────────────────────────────────────────────── */
%token <event> TX_INITIATED
%token <event> TX_AUTHORIZED
%token <event> TX_SETTLED
%token <event> TX_DECLINED
%token <event> TX_REVERSED

/* ── Nonterminal types ──────────────────────────────────────────────── */
%type <tx> transaction
%type <tx> settled_flow
%type <tx> declined_flow
%type <tx> reversed_flow

%start transaction

%%

/*
 * Each alternative begins with a token that uniquely identifies the path,
 * so the LALR(1) table has no shift/reduce conflicts and no intermediate
 * accepting prefixes that would trigger a spurious speculative callback.
 */
transaction
    : TX_INITIATED settled_flow
      {
          $$ = $2;
          strncpy($$.tx_id, $1.tx_id, sizeof($$.tx_id) - 1);
          $$.initiated_ts = $1.ts;
          finalize_tx(&$$);
          if (ctx) ((TxCtx *)ctx)->latest_tx = $$;
      }
    | TX_INITIATED declined_flow
      {
          $$ = $2;
          strncpy($$.tx_id, $1.tx_id, sizeof($$.tx_id) - 1);
          $$.initiated_ts = $1.ts;
          finalize_tx(&$$);
          if (ctx) ((TxCtx *)ctx)->latest_tx = $$;
      }
    | TX_INITIATED reversed_flow
      {
          $$ = $2;
          strncpy($$.tx_id, $1.tx_id, sizeof($$.tx_id) - 1);
          $$.initiated_ts = $1.ts;
          finalize_tx(&$$);
          if (ctx) ((TxCtx *)ctx)->latest_tx = $$;
      }
    ;

settled_flow
    : TX_AUTHORIZED TX_SETTLED
      {
          init_tx_attrs(&$$);
          $$.final_ts   = $2.ts;
          $$.authorized = 1;
          $$.settled    = 1;
          strcpy($$.final_status, "SETTLED");
      }
    ;

declined_flow
    : TX_DECLINED
      {
          init_tx_attrs(&$$);
          $$.final_ts = $1.ts;
          $$.declined = 1;
          strcpy($$.final_status, "DECLINED");
      }
    ;

reversed_flow
    : TX_AUTHORIZED TX_REVERSED
      {
          init_tx_attrs(&$$);
          $$.final_ts   = $2.ts;
          $$.authorized = 1;
          $$.reversed   = 1;
          strcpy($$.final_status, "REVERSED");
      }
    ;

%%
