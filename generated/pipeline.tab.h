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

#ifndef YY_PIP_GENERATED_PIPELINE_TAB_H_INCLUDED
# define YY_PIP_GENERATED_PIPELINE_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef PIPDEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define PIPDEBUG 1
#  else
#   define PIPDEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define PIPDEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined PIPDEBUG */
#if PIPDEBUG
extern int pipdebug;
#endif
/* "%code requires" blocks.  */
#line 34 "grammar/pipeline.y"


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


#line 104 "generated/pipeline.tab.h"

/* Token kinds.  */
#ifndef PIPTOKENTYPE
# define PIPTOKENTYPE
  enum piptokentype
  {
    PIPEMPTY = -2,
    PIPEOF = 0,                    /* "end of file"  */
    PIPerror = 256,                /* error  */
    PIPUNDEF = 257,                /* "invalid token"  */
    BUILD_STARTED = 258,           /* BUILD_STARTED  */
    BUILD_PASSED = 259,            /* BUILD_PASSED  */
    BUILD_FAILED = 260,            /* BUILD_FAILED  */
    TESTS_PASSED = 261,            /* TESTS_PASSED  */
    TESTS_FAILED = 262,            /* TESTS_FAILED  */
    DEPLOY_STARTED = 263,          /* DEPLOY_STARTED  */
    DEPLOY_SUCCESS = 264,          /* DEPLOY_SUCCESS  */
    DEPLOY_FAILED = 265            /* DEPLOY_FAILED  */
  };
  typedef enum piptokentype piptoken_kind_t;
#endif

/* Value type.  */
#if ! defined PIPSTYPE && ! defined PIPSTYPE_IS_DECLARED
union PIPSTYPE
{
#line 118 "grammar/pipeline.y"

    PipEventData  event;
    PipelineAttrs pipeline;

#line 136 "generated/pipeline.tab.h"

};
typedef union PIPSTYPE PIPSTYPE;
# define PIPSTYPE_IS_TRIVIAL 1
# define PIPSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined PIPLTYPE && ! defined PIPLTYPE_IS_DECLARED
typedef struct PIPLTYPE PIPLTYPE;
struct PIPLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define PIPLTYPE_IS_DECLARED 1
# define PIPLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct pippstate pippstate;


int pippush_parse (pippstate *ps,
                  int pushed_char, PIPSTYPE const *pushed_val, PIPLTYPE *pushed_loc, void *ctx);

pippstate *pippstate_new (void);
void pippstate_delete (pippstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*pipprefix_callback) (pippstate *ps, pippstate *completed, PIPSTYPE const *result);
void pippstate_set_prefix_callback (pippstate *ps, pipprefix_callback callback);


#endif /* !YY_PIP_GENERATED_PIPELINE_TAB_H_INCLUDED  */
