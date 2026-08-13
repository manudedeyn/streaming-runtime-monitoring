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

#ifndef YY_TX_GENERATED_TX_TAB_H_INCLUDED
# define YY_TX_GENERATED_TX_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef TXDEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define TXDEBUG 1
#  else
#   define TXDEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define TXDEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined TXDEBUG */
#if TXDEBUG
extern int txdebug;
#endif
/* "%code requires" blocks.  */
#line 29 "grammar/tx.y"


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


#line 102 "generated/tx.tab.h"

/* Token kinds.  */
#ifndef TXTOKENTYPE
# define TXTOKENTYPE
  enum txtokentype
  {
    TXEMPTY = -2,
    TXEOF = 0,                     /* "end of file"  */
    TXerror = 256,                 /* error  */
    TXUNDEF = 257,                 /* "invalid token"  */
    TX_INITIATED = 258,            /* TX_INITIATED  */
    TX_AUTHORIZED = 259,           /* TX_AUTHORIZED  */
    TX_SETTLED = 260,              /* TX_SETTLED  */
    TX_DECLINED = 261,             /* TX_DECLINED  */
    TX_REVERSED = 262              /* TX_REVERSED  */
  };
  typedef enum txtokentype txtoken_kind_t;
#endif

/* Value type.  */
#if ! defined TXSTYPE && ! defined TXSTYPE_IS_DECLARED
union TXSTYPE
{
#line 111 "grammar/tx.y"

    TxEventData event;
    TxAttrs     tx;

#line 131 "generated/tx.tab.h"

};
typedef union TXSTYPE TXSTYPE;
# define TXSTYPE_IS_TRIVIAL 1
# define TXSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined TXLTYPE && ! defined TXLTYPE_IS_DECLARED
typedef struct TXLTYPE TXLTYPE;
struct TXLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define TXLTYPE_IS_DECLARED 1
# define TXLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct txpstate txpstate;


int txpush_parse (txpstate *ps,
                  int pushed_char, TXSTYPE const *pushed_val, TXLTYPE *pushed_loc, void *ctx);

txpstate *txpstate_new (void);
void txpstate_delete (txpstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*txprefix_callback) (txpstate *ps, txpstate *completed, TXSTYPE const *result);
void txpstate_set_prefix_callback (txpstate *ps, txprefix_callback callback);


#endif /* !YY_TX_GENERATED_TX_TAB_H_INCLUDED  */
