/*
 * pipeline_full.y — Extended CI/CD pipeline grammar (long phrases + branching).
 *
 * Start symbol: pipeline_full (parses exactly ONE pipeline run lifecycle)
 *
 * Three outcomes, two branch points:
 *
 *   1. happy path        — 21 events, ends SMOKE_TEST_COMPLETED  ("DEPLOYED")
 *   2. compile failure   —  7 events, ends COMPILE_FAILED        ("COMPILE_FAILED")
 *   3. deploy failure    — 19 events, ends DEPLOY_FAILED         ("DEPLOY_FAILED")
 *
 * All three share the early prefix:
 *
 *   BUILD_STARTED CHECKOUT_STARTED CHECKOUT_COMPLETED
 *   DEPS_INSTALL_STARTED DEPS_INSTALL_COMPLETED COMPILE_STARTED
 *
 * Then the first branch fires (COMPILE_FAILED vs COMPILE_COMPLETED). The
 * happy and deploy-failure flows continue through the test/lint/scan/build
 * stages up to DEPLOY_STARTED, where the second branch fires (DEPLOY_FAILED
 * vs DEPLOY_COMPLETED).
 *
 * Grammar structure (all flows shown):
 *
 *   pipeline_full
 *     : BUILD_STARTED CHECKOUT_STARTED CHECKOUT_COMPLETED
 *       DEPS_INSTALL_STARTED DEPS_INSTALL_COMPLETED COMPILE_STARTED
 *       after_compile
 *     ;
 *
 *   after_compile
 *     : COMPILE_FAILED
 *     | COMPILE_COMPLETED test_to_deploy
 *     ;
 *
 *   test_to_deploy
 *     : UNIT_TESTS_STARTED UNIT_TESTS_COMPLETED
 *       INTEGRATION_TESTS_STARTED INTEGRATION_TESTS_COMPLETED
 *       LINT_STARTED LINT_COMPLETED
 *       SECURITY_SCAN_STARTED SECURITY_SCAN_COMPLETED
 *       ARTIFACT_BUILD_STARTED ARTIFACT_BUILD_COMPLETED
 *       DEPLOY_STARTED
 *       after_deploy
 *     ;
 *
 *   after_deploy
 *     : DEPLOY_FAILED
 *     | DEPLOY_COMPLETED SMOKE_TEST_STARTED SMOKE_TEST_COMPLETED
 *     ;
 *
 * LALR(1): each branch point disambiguates on one lookahead token, both of
 * which are unique to their branch. Conflict-free.
 *
 * Prefix-free: each accepting flow ends in a token that appears only at
 * the final position of that flow (COMPILE_FAILED, DEPLOY_FAILED,
 * SMOKE_TEST_COMPLETED), so no proper prefix of one flow is a complete
 * sentence of another.
 *
 * SLA threshold: 1800 seconds (30 minutes) from BUILD_STARTED to the
 * final event of the chosen flow.
 */

/* ── Type definitions emitted into the generated header ─────────────── */
%code requires {

typedef struct PipelineFullStats {
    int       total_pipelines;
    int       deployed;
    int       compile_failures;
    int       deploy_failures;
    int       sla_breaches;
    long long total_duration_ms;
    char      last_pipeline_id[64];
    char      last_status[32];
    double    last_duration_seconds;
    int       last_sla_breached;
    int       _pad;
} PipelineFullStats;

typedef struct PipelineFullAttrs {
    char      pipeline_id[64];
    long long start_ts;
    long long end_ts;
    char      final_status[32];   /* "DEPLOYED" | "COMPILE_FAILED" | "DEPLOY_FAILED" */
    double    duration_seconds;
    int       sla_breached;
} PipelineFullAttrs;

typedef struct PipFullEventData {
    char      pipeline_id[64];
    long long ts;
} PipFullEventData;

typedef struct PipFullCtx {
    int               suppress_output;
    PipelineFullAttrs latest_pipeline;
} PipFullCtx;

typedef struct PIPFLTYPE PIPFLTYPE;
void pipferror(PIPFLTYPE *locp, void *ctx, const char *msg);

} /* end %code requires */

/* ── Implementation helpers ─────────────────────────────────────────── */
%code {

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void init_pipeline_full_attrs(PipelineFullAttrs *a) {
    memset(a, 0, sizeof(*a));
    strcpy(a->final_status, "RUNNING");
}

static void finalize_pipeline_full(PipelineFullAttrs *a) {
    if (a->start_ts > 0 && a->end_ts > 0) {
        a->duration_seconds = (double)(a->end_ts - a->start_ts) / 1000.0;
        a->sla_breached     = (a->duration_seconds > 1800.0) ? 1 : 0;
    }
}

void pipferror(PIPFLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((PipFullCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "pipeline_full parse error: %s\n", msg);
}

} /* end %code */

/* ── Parser configuration ───────────────────────────────────────────── */
%define api.pure   full
%define api.push-pull push
%define api.prefix {pipf}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

/* ── Semantic value union ───────────────────────────────────────────── */
%union {
    PipFullEventData  event;
    PipelineFullAttrs pipeline;
}

/* ── Tokens (21 happy-path + 2 failure terminals = 23 total) ────────── */
%token <event> BUILD_STARTED
%token <event> CHECKOUT_STARTED
%token <event> CHECKOUT_COMPLETED
%token <event> DEPS_INSTALL_STARTED
%token <event> DEPS_INSTALL_COMPLETED
%token <event> COMPILE_STARTED
%token <event> COMPILE_COMPLETED
%token <event> COMPILE_FAILED
%token <event> UNIT_TESTS_STARTED
%token <event> UNIT_TESTS_COMPLETED
%token <event> INTEGRATION_TESTS_STARTED
%token <event> INTEGRATION_TESTS_COMPLETED
%token <event> LINT_STARTED
%token <event> LINT_COMPLETED
%token <event> SECURITY_SCAN_STARTED
%token <event> SECURITY_SCAN_COMPLETED
%token <event> ARTIFACT_BUILD_STARTED
%token <event> ARTIFACT_BUILD_COMPLETED
%token <event> DEPLOY_STARTED
%token <event> DEPLOY_COMPLETED
%token <event> DEPLOY_FAILED
%token <event> SMOKE_TEST_STARTED
%token <event> SMOKE_TEST_COMPLETED

/* ── Nonterminal types ──────────────────────────────────────────────── */
%type <pipeline> pipeline_full
%type <pipeline> after_compile
%type <pipeline> test_to_deploy
%type <pipeline> after_deploy

%start pipeline_full

%%

/*
 * Start-symbol action: pull pipeline_id + start_ts from the leading
 * BUILD_STARTED event, take everything else (end_ts, final_status) from
 * the chosen branch's bottom-up result, then finalize duration and SLA.
 */
pipeline_full
    : BUILD_STARTED
      CHECKOUT_STARTED              CHECKOUT_COMPLETED
      DEPS_INSTALL_STARTED          DEPS_INSTALL_COMPLETED
      COMPILE_STARTED
      after_compile
      {
          $$ = $7;
          strncpy($$.pipeline_id, $1.pipeline_id, sizeof($$.pipeline_id) - 1);
          $$.start_ts = $1.ts;
          finalize_pipeline_full(&$$);
          if (ctx) ((PipFullCtx *)ctx)->latest_pipeline = $$;
      }
    ;

after_compile
    : COMPILE_FAILED
      {
          init_pipeline_full_attrs(&$$);
          $$.end_ts = $1.ts;
          strcpy($$.final_status, "COMPILE_FAILED");
      }
    | COMPILE_COMPLETED test_to_deploy
      {
          $$ = $2;
      }
    ;

test_to_deploy
    : UNIT_TESTS_STARTED            UNIT_TESTS_COMPLETED
      INTEGRATION_TESTS_STARTED     INTEGRATION_TESTS_COMPLETED
      LINT_STARTED                  LINT_COMPLETED
      SECURITY_SCAN_STARTED         SECURITY_SCAN_COMPLETED
      ARTIFACT_BUILD_STARTED        ARTIFACT_BUILD_COMPLETED
      DEPLOY_STARTED
      after_deploy
      {
          $$ = $12;
      }
    ;

after_deploy
    : DEPLOY_FAILED
      {
          init_pipeline_full_attrs(&$$);
          $$.end_ts = $1.ts;
          strcpy($$.final_status, "DEPLOY_FAILED");
      }
    | DEPLOY_COMPLETED SMOKE_TEST_STARTED SMOKE_TEST_COMPLETED
      {
          init_pipeline_full_attrs(&$$);
          $$.end_ts = $3.ts;
          strcpy($$.final_status, "DEPLOYED");
      }
    ;

%%
