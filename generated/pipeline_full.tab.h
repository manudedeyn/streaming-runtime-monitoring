/* A Bison parser, made by GNU Bison 3.8.2.64-8034-modified.  */

/* Bison interface for Yacc-like parsers in C

   Copyright (C) 1984, 1989-1990, 2000-2015, 2018-2022, 2025 Free Software
   Foundation, Inc.

   This program is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <https://www.gnu.org/licenses/>.  */

/* As a special exception, you may create a larger work that contains
   part or all of the Bison parser skeleton and distribute that work
   under terms of your choice, so long as that work isn't itself a
   parser generator using the skeleton or a modified version thereof
   as a parser skeleton.  Alternatively, if you modify or redistribute
   the parser skeleton itself, you may (at your option) remove this
   special exception, which will cause the skeleton and the resulting
   Bison output files to be licensed under the GNU General Public
   License without this special exception.

   This special exception was added by the Free Software Foundation in
   version 2.2 of Bison.  */

/* DO NOT RELY ON FEATURES THAT ARE NOT DOCUMENTED in the manual,
   especially those whose name start with YY_ or yy_.  They are
   private implementation details that can be changed or removed.  */

#ifndef YY_PIPF_GENERATED_PIPELINE_FULL_TAB_H_INCLUDED
# define YY_PIPF_GENERATED_PIPELINE_FULL_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef PIPFDEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define PIPFDEBUG 1
#  else
#   define PIPFDEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define PIPFDEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined PIPFDEBUG */
#if PIPFDEBUG
extern int pipfdebug;
#endif
/* "%code requires" blocks.  */
#line 63 "grammar/pipeline_full.y"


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


#line 97 "generated/pipeline_full.tab.h"

/* Token kinds.  */
#ifndef PIPFTOKENTYPE
# define PIPFTOKENTYPE
  enum pipftokentype
  {
    PIPFEMPTY = -2,
    PIPFEOF = 0,                   /* "end of file"  */
    PIPFerror = 256,               /* error  */
    PIPFUNDEF = 257,               /* "invalid token"  */
    BUILD_STARTED = 258,           /* BUILD_STARTED  */
    CHECKOUT_STARTED = 259,        /* CHECKOUT_STARTED  */
    CHECKOUT_COMPLETED = 260,      /* CHECKOUT_COMPLETED  */
    DEPS_INSTALL_STARTED = 261,    /* DEPS_INSTALL_STARTED  */
    DEPS_INSTALL_COMPLETED = 262,  /* DEPS_INSTALL_COMPLETED  */
    COMPILE_STARTED = 263,         /* COMPILE_STARTED  */
    COMPILE_COMPLETED = 264,       /* COMPILE_COMPLETED  */
    COMPILE_FAILED = 265,          /* COMPILE_FAILED  */
    UNIT_TESTS_STARTED = 266,      /* UNIT_TESTS_STARTED  */
    UNIT_TESTS_COMPLETED = 267,    /* UNIT_TESTS_COMPLETED  */
    INTEGRATION_TESTS_STARTED = 268, /* INTEGRATION_TESTS_STARTED  */
    INTEGRATION_TESTS_COMPLETED = 269, /* INTEGRATION_TESTS_COMPLETED  */
    LINT_STARTED = 270,            /* LINT_STARTED  */
    LINT_COMPLETED = 271,          /* LINT_COMPLETED  */
    SECURITY_SCAN_STARTED = 272,   /* SECURITY_SCAN_STARTED  */
    SECURITY_SCAN_COMPLETED = 273, /* SECURITY_SCAN_COMPLETED  */
    ARTIFACT_BUILD_STARTED = 274,  /* ARTIFACT_BUILD_STARTED  */
    ARTIFACT_BUILD_COMPLETED = 275, /* ARTIFACT_BUILD_COMPLETED  */
    DEPLOY_STARTED = 276,          /* DEPLOY_STARTED  */
    DEPLOY_COMPLETED = 277,        /* DEPLOY_COMPLETED  */
    DEPLOY_FAILED = 278,           /* DEPLOY_FAILED  */
    SMOKE_TEST_STARTED = 279,      /* SMOKE_TEST_STARTED  */
    SMOKE_TEST_COMPLETED = 280     /* SMOKE_TEST_COMPLETED  */
  };
  typedef enum pipftokentype pipftoken_kind_t;
#endif

/* Value type.  */
#if ! defined PIPFSTYPE && ! defined PIPFSTYPE_IS_DECLARED
union PIPFSTYPE
{
#line 140 "grammar/pipeline_full.y"

    PipFullEventData  event;
    PipelineFullAttrs pipeline;

#line 144 "generated/pipeline_full.tab.h"

};
typedef union PIPFSTYPE PIPFSTYPE;
# define PIPFSTYPE_IS_TRIVIAL 1
# define PIPFSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined PIPFLTYPE && ! defined PIPFLTYPE_IS_DECLARED
typedef struct PIPFLTYPE PIPFLTYPE;
struct PIPFLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define PIPFLTYPE_IS_DECLARED 1
# define PIPFLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct pipfpstate pipfpstate;


int pipfpush_parse (pipfpstate *ps,
                  int pushed_char, PIPFSTYPE const *pushed_val, PIPFLTYPE *pushed_loc, void *ctx);

pipfpstate *pipfpstate_new (void);
void pipfpstate_delete (pipfpstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*pipfprefix_callback) (pipfpstate *ps, pipfpstate *completed, PIPFSTYPE const *result);
void pipfpstate_set_prefix_callback (pipfpstate *ps, pipfprefix_callback callback);


#endif /* !YY_PIPF_GENERATED_PIPELINE_FULL_TAB_H_INCLUDED  */
