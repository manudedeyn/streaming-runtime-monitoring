/*
 * session.y — long-phrase "session" grammar for the reparse-cost scenario.
 *
 * One subject lifecycle = SESSION_START, a long run of ACTION events, then
 * SESSION_END. The phrase length N (= 2 + number of ACTIONs) is chosen at
 * RUNTIME by the driver, so a single generated parser covers the whole
 * phrase-length sweep.
 *
 * Why this grammar (and not a plain linear chain):
 *   `actions` is LEFT-RECURSIVE, so every ACTION reduces immediately
 *   (`actions ACTION -> actions`) and the parse stack stays at depth ~2
 *   no matter how long the session is. The speculative clone therefore
 *   deep-copies an O(1) stack on every event — so incremental detection is
 *   O(1) per event, O(N) per phrase. Stock Bison has no boundary primitive,
 *   so it must buffer-and-reparse: O(k) per event, O(N^2) per phrase. That
 *   asymptotic gap is the point of the experiment.
 *
 * Prefix-free: a complete session ends in SESSION_END, a terminal that
 * appears nowhere else, so the speculative EOF probe only accepts at the
 * true phrase boundary.
 *
 * Generated two ways (same grammar, same tables):
 *   - incremental : bison -S clean-bison/data/skeletons/yacc.c   (clone hook)
 *   - stock       : bison                                        (default skeleton)
 */

%code requires {

typedef struct PhEvent { long long ts; } PhEvent;

typedef struct PhAttrs {
    long long start_ts;
    long long end_ts;
    int       n_actions;
    int       complete;
} PhAttrs;

typedef struct PhCtx {
    int     suppress_output;
    PhAttrs latest;   /* written by the session action; read after push */
} PhCtx;

typedef struct PHLTYPE PHLTYPE;
void pherror(PHLTYPE *locp, void *ctx, const char *msg);

}

%code {
#include <stdio.h>
#include <string.h>
void pherror(PHLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((PhCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "session parse error: %s\n", msg);
}
}

%define api.pure   full
%define api.push-pull push
%define api.prefix {ph}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

%union {
    PhEvent event;
    PhAttrs attrs;
    long    count;
}

%token <event> SESSION_START
%token <event> ACTION
%token <event> SESSION_END

%type <attrs> session
%type <count> actions

%start session

%%

session
    : SESSION_START actions SESSION_END
      {
          $$.start_ts  = $1.ts;
          $$.end_ts    = $3.ts;
          $$.n_actions = (int)$2;
          $$.complete  = 1;
          if (ctx) ((PhCtx *)ctx)->latest = $$;
      }
    ;

actions
    : ACTION            { $$ = 1; }
    | actions ACTION    { $$ = $1 + 1; }
    ;

%%
