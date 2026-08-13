/* A Bison parser, made by GNU Bison 3.8.2.  */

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

#ifndef YY_TR_GEN_TRACE_INCR_TRACE_TAB_H_INCLUDED
# define YY_TR_GEN_TRACE_INCR_TRACE_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef TRDEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define TRDEBUG 1
#  else
#   define TRDEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define TRDEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined TRDEBUG */
#if TRDEBUG
extern int trdebug;
#endif
/* "%code requires" blocks.  */
#line 34 "trace.y"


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


#line 87 "gen_trace_incr/trace.tab.h"

/* Token kinds.  */
#ifndef TRTOKENTYPE
# define TRTOKENTYPE
  enum trtokentype
  {
    TREMPTY = -2,
    TREOF = 0,                     /* "end of file"  */
    TRerror = 256,                 /* error  */
    TRUNDEF = 257,                 /* "invalid token"  */
    TRACE_START = 258,             /* TRACE_START  */
    SPAN_OK = 259,                 /* SPAN_OK  */
    SPAN_ERROR = 260,              /* SPAN_ERROR  */
    TRACE_END = 261                /* TRACE_END  */
  };
  typedef enum trtokentype trtoken_kind_t;
#endif

/* Value type.  */
#if ! defined TRSTYPE && ! defined TRSTYPE_IS_DECLARED
union TRSTYPE
{
#line 86 "trace.y"

    TrEvent event;
    TrAttrs attrs;

#line 115 "gen_trace_incr/trace.tab.h"

};
typedef union TRSTYPE TRSTYPE;
# define TRSTYPE_IS_TRIVIAL 1
# define TRSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined TRLTYPE && ! defined TRLTYPE_IS_DECLARED
typedef struct TRLTYPE TRLTYPE;
struct TRLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define TRLTYPE_IS_DECLARED 1
# define TRLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct trpstate trpstate;


int trpush_parse (trpstate *ps,
                  int pushed_char, TRSTYPE const *pushed_val, TRLTYPE *pushed_loc, void *ctx);

trpstate *trpstate_new (void);
void trpstate_delete (trpstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*trprefix_callback) (trpstate *ps, trpstate *completed, TRSTYPE const *result);
void trpstate_set_prefix_callback (trpstate *ps, trprefix_callback callback);


#endif /* !YY_TR_GEN_TRACE_INCR_TRACE_TAB_H_INCLUDED  */
