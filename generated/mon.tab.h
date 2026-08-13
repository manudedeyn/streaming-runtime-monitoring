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

#ifndef YY_MON_GENERATED_MON_TAB_H_INCLUDED
# define YY_MON_GENERATED_MON_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef MONDEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define MONDEBUG 1
#  else
#   define MONDEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define MONDEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined MONDEBUG */
#if MONDEBUG
extern int mondebug;
#endif
/* "%code requires" blocks.  */
#line 31 "grammar/mon.y"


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


#line 108 "generated/mon.tab.h"

/* Token kinds.  */
#ifndef MONTOKENTYPE
# define MONTOKENTYPE
  enum montokentype
  {
    MONEMPTY = -2,
    MONEOF = 0,                    /* "end of file"  */
    MONerror = 256,                /* error  */
    MONUNDEF = 257,                /* "invalid token"  */
    ORDER_CREATED = 258,           /* ORDER_CREATED  */
    PAYMENT_AUTHORIZED = 259,      /* PAYMENT_AUTHORIZED  */
    PAYMENT_FAILED = 260,          /* PAYMENT_FAILED  */
    INVENTORY_RESERVED = 261,      /* INVENTORY_RESERVED  */
    INVENTORY_UNAVAILABLE = 262,   /* INVENTORY_UNAVAILABLE  */
    SHIPMENT_CREATED = 263,        /* SHIPMENT_CREATED  */
    ORDER_COMPLETED = 264,         /* ORDER_COMPLETED  */
    ORDER_CANCELLED = 265          /* ORDER_CANCELLED  */
  };
  typedef enum montokentype montoken_kind_t;
#endif

/* Value type.  */
#if ! defined MONSTYPE && ! defined MONSTYPE_IS_DECLARED
union MONSTYPE
{
#line 119 "grammar/mon.y"

    EventData  event;
    OrderAttrs order;

#line 140 "generated/mon.tab.h"

};
typedef union MONSTYPE MONSTYPE;
# define MONSTYPE_IS_TRIVIAL 1
# define MONSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined MONLTYPE && ! defined MONLTYPE_IS_DECLARED
typedef struct MONLTYPE MONLTYPE;
struct MONLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define MONLTYPE_IS_DECLARED 1
# define MONLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct monpstate monpstate;


int monpush_parse (monpstate *ps,
                  int pushed_char, MONSTYPE const *pushed_val, MONLTYPE *pushed_loc, void *ctx);

monpstate *monpstate_new (void);
void monpstate_delete (monpstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*monprefix_callback) (monpstate *ps, monpstate *completed, MONSTYPE const *result);
void monpstate_set_prefix_callback (monpstate *ps, monprefix_callback callback);


#endif /* !YY_MON_GENERATED_MON_TAB_H_INCLUDED  */
