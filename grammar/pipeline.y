/*
 * pipeline.y — CI/CD pipeline lifecycle grammar.
 *
 * Start symbol: pipeline (parses exactly ONE pipeline run lifecycle)
 *
 * Four flows — each path branches on the token immediately after
 * BUILD_STARTED, so there are no LALR(1) conflicts:
 *
 *   success_flow    : BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_SUCCESS
 *   build_fail_flow : BUILD_FAILED
 *   test_fail_flow  : BUILD_PASSED TESTS_FAILED
 *   deploy_fail_flow: BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_FAILED
 *
 * Grammar structure:
 *   pipeline : BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_SUCCESS
 *            | BUILD_STARTED BUILD_FAILED
 *            | BUILD_STARTED BUILD_PASSED TESTS_FAILED
 *            | BUILD_STARTED BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_FAILED
 *
 * SLA threshold: 600 seconds (10 minutes) from BUILD_STARTED to final event.
 *
 * Attributes computed per phrase (PipelineAttrs):
 *   pipeline_id, start_ts, end_ts, build_ok, tests_ok, deployed,
 *   build_failed, tests_failed, deploy_failed, final_status,
 *   duration_seconds, sla_breached
 *
 * Aggregate across phrases (PipelineStats):
 *   total_pipelines, deployed, build_failures, test_failures,
 *   deploy_failures, sla_breaches, total_duration_ms,
 *   last_pipeline_id, last_status, last_duration_seconds
 */

/* ── Type definitions emitted into the generated header ─────────────── */
%code requires {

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
    int       _pad;
} PipelineStats;

typedef struct PipelineAttrs {
    char      pipeline_id[64];
    long long start_ts;
    long long end_ts;
    int       build_ok;
    int       tests_ok;
    int       deployed;
    int       build_failed;
    int       tests_failed;
    int       deploy_failed;
    char      final_status[32];
    double    duration_seconds;
    int       sla_breached;
} PipelineAttrs;

typedef struct PipEventData {
    char      pipeline_id[64];
    long long ts;
} PipEventData;

typedef struct PipCtx {
    int           suppress_output;
    PipelineAttrs latest_pipeline;
} PipCtx;

typedef struct PIPLTYPE PIPLTYPE;
void piperror(PIPLTYPE *locp, void *ctx, const char *msg);

} /* end %code requires */

/* ── Implementation helpers ─────────────────────────────────────────── */
%code {

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void init_pipeline_attrs(PipelineAttrs *a) {
    memset(a, 0, sizeof(*a));
    strcpy(a->final_status, "RUNNING");
}

static void finalize_pipeline(PipelineAttrs *a) {
    if (a->start_ts > 0 && a->end_ts > 0) {
        a->duration_seconds = (double)(a->end_ts - a->start_ts) / 1000.0;
        a->sla_breached     = (a->duration_seconds > 600.0) ? 1 : 0;
    }
}

void piperror(PIPLTYPE *locp, void *ctx, const char *msg) {
    (void)locp;
    if (ctx && ((PipCtx *)ctx)->suppress_output) return;
    fprintf(stderr, "pipeline parse error: %s\n", msg);
}

} /* end %code */

/* ── Parser configuration ───────────────────────────────────────────── */
%define api.pure   full
%define api.push-pull push
%define api.prefix {pip}
%locations

%parse-param { void *ctx }
%lex-param   { void *ctx }

/* ── Semantic value union ───────────────────────────────────────────── */
%union {
    PipEventData  event;
    PipelineAttrs pipeline;
}

/* ── Tokens ─────────────────────────────────────────────────────────── */
%token <event> BUILD_STARTED
%token <event> BUILD_PASSED
%token <event> BUILD_FAILED
%token <event> TESTS_PASSED
%token <event> TESTS_FAILED
%token <event> DEPLOY_STARTED
%token <event> DEPLOY_SUCCESS
%token <event> DEPLOY_FAILED

/* ── Nonterminal types ──────────────────────────────────────────────── */
%type <pipeline> pipeline
%type <pipeline> success_flow
%type <pipeline> build_fail_flow
%type <pipeline> test_fail_flow
%type <pipeline> deploy_fail_flow

%start pipeline

%%

/*
 * After BUILD_STARTED, the next token (BUILD_PASSED vs BUILD_FAILED)
 * uniquely determines the path — no shift/reduce conflicts.
 * Within BUILD_PASSED paths, TESTS_PASSED vs TESTS_FAILED splits further.
 * Within the TESTS_PASSED path, DEPLOY_SUCCESS vs DEPLOY_FAILED splits last.
 * No intermediate state is a valid accepting prefix, so the speculative
 * callback never fires prematurely.
 */
pipeline
    : BUILD_STARTED success_flow
      {
          $$ = $2;
          strncpy($$.pipeline_id, $1.pipeline_id, sizeof($$.pipeline_id) - 1);
          $$.start_ts = $1.ts;
          finalize_pipeline(&$$);
          if (ctx) ((PipCtx *)ctx)->latest_pipeline = $$;
      }
    | BUILD_STARTED build_fail_flow
      {
          $$ = $2;
          strncpy($$.pipeline_id, $1.pipeline_id, sizeof($$.pipeline_id) - 1);
          $$.start_ts = $1.ts;
          finalize_pipeline(&$$);
          if (ctx) ((PipCtx *)ctx)->latest_pipeline = $$;
      }
    | BUILD_STARTED test_fail_flow
      {
          $$ = $2;
          strncpy($$.pipeline_id, $1.pipeline_id, sizeof($$.pipeline_id) - 1);
          $$.start_ts = $1.ts;
          finalize_pipeline(&$$);
          if (ctx) ((PipCtx *)ctx)->latest_pipeline = $$;
      }
    | BUILD_STARTED deploy_fail_flow
      {
          $$ = $2;
          strncpy($$.pipeline_id, $1.pipeline_id, sizeof($$.pipeline_id) - 1);
          $$.start_ts = $1.ts;
          finalize_pipeline(&$$);
          if (ctx) ((PipCtx *)ctx)->latest_pipeline = $$;
      }
    ;

success_flow
    : BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_SUCCESS
      {
          init_pipeline_attrs(&$$);
          $$.end_ts    = $4.ts;
          $$.build_ok  = 1;
          $$.tests_ok  = 1;
          $$.deployed  = 1;
          strcpy($$.final_status, "DEPLOYED");
      }
    ;

build_fail_flow
    : BUILD_FAILED
      {
          init_pipeline_attrs(&$$);
          $$.end_ts       = $1.ts;
          $$.build_failed = 1;
          strcpy($$.final_status, "BUILD_FAILED");
      }
    ;

test_fail_flow
    : BUILD_PASSED TESTS_FAILED
      {
          init_pipeline_attrs(&$$);
          $$.end_ts       = $2.ts;
          $$.build_ok     = 1;
          $$.tests_failed = 1;
          strcpy($$.final_status, "TESTS_FAILED");
      }
    ;

deploy_fail_flow
    : BUILD_PASSED TESTS_PASSED DEPLOY_STARTED DEPLOY_FAILED
      {
          init_pipeline_attrs(&$$);
          $$.end_ts        = $4.ts;
          $$.build_ok      = 1;
          $$.tests_ok      = 1;
          $$.deploy_failed = 1;
          strcpy($$.final_status, "DEPLOY_FAILED");
      }
    ;

%%
