/*
 * sla_tier.y — feasibility probe for INHERITED attributes on the speculative
 * clone (the "achievable half" of L-attributed: left-context inheritance).
 *
 * A session announces an SLA threshold up front (TIER), then streams MEASURE
 * events, then closes (SESSION_END). Each MEASURE must be judged against the
 * threshold declared earlier. The threshold is an INHERITED attribute of the
 * `checks` list: it flows from `tier` (a LEFT sibling) DOWN into the place
 * where each measure is evaluated. It is read with Bison's $0 stack access
 * (the standard way to implement an inherited attribute on an LR parser):
 * because the grammar guarantees `tier` always sits immediately below
 * `checks` on the parse stack, $<thr>0 inside the `checks` rules is exactly
 * the inherited tier value.
 *
 * The question this answers: does a real inherited attribute (a) evaluate
 * correctly and (b) still compose with the speculative clone (snapshot fires
 * only at the true boundary, clone copies the inherited value consistently)?
 *
 * Conflict-free LALR(1); prefix-free (ends in SESSION_END); `checks` is
 * left-recursive so the stack stays shallow (clone stays O(1)).
 */

%code requires {

typedef struct LEvent { long long ts; long value; } LEvent;

typedef struct LAttrs {
    long threshold;   /* the inherited tier threshold, echoed into the result */
    int  checks;
    int  breaches;
    int  complete;
} LAttrs;

typedef struct LCtx {
    int    suppress_output;
    LAttrs latest;
} LCtx;

typedef struct SLALTYPE SLALTYPE;
void slaerror(SLALTYPE *locp, void *ctx, const char *msg);

}

%code {
#include <stdio.h>
#include <string.h>
void slaerror(SLALTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((LCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "sla parse error: %s\n", msg);
}
}

%define api.pure   full
%define api.push-pull push
%define api.prefix {sla}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

%union {
    LEvent event;
    long   thr;
    LAttrs attrs;
}

%token <event> TIER
%token <event> MEASURE
%token <event> SESSION_END

%type <thr>    tier
%type <event>  check
%type <attrs>  checks session

%start session

%%

session
    : tier checks SESSION_END
      {
          $$ = $2;
          $$.threshold = $1;   /* synthesised up from the checks subtree */
          $$.complete  = 1;
          if (ctx) ((LCtx *)ctx)->latest = $$;
      }
    ;

tier
    : TIER { $$ = $1.value; }   /* the threshold declared up front */
    ;

check
    : MEASURE { $$ = $1; }
    ;

checks
    : check
      {
          long thr = $<thr>0;   /* INHERITED: tier threshold from the left sibling on the stack */
          memset(&$$, 0, sizeof($$));
          $$.threshold = thr;
          $$.checks    = 1;
          $$.breaches  = ($1.value > thr) ? 1 : 0;
      }
    | checks check
      {
          long thr = $<thr>0;   /* INHERITED: same tier threshold, still at a fixed stack offset */
          $$ = $1;
          $$.checks   += 1;
          $$.breaches += ($2.value > thr) ? 1 : 0;
      }
    ;

%%
