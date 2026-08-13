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

#ifndef YY_SLA_GEN_INCR_SLA_TIER_TAB_H_INCLUDED
# define YY_SLA_GEN_INCR_SLA_TIER_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef SLADEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define SLADEBUG 1
#  else
#   define SLADEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define SLADEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined SLADEBUG */
#if SLADEBUG
extern int sladebug;
#endif
/* "%code requires" blocks.  */
#line 23 "sla_tier.y"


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


#line 78 "gen_incr/sla_tier.tab.h"

/* Token kinds.  */
#ifndef SLATOKENTYPE
# define SLATOKENTYPE
  enum slatokentype
  {
    SLAEMPTY = -2,
    SLAEOF = 0,                    /* "end of file"  */
    SLAerror = 256,                /* error  */
    SLAUNDEF = 257,                /* "invalid token"  */
    TIER = 258,                    /* TIER  */
    MEASURE = 259,                 /* MEASURE  */
    SESSION_END = 260              /* SESSION_END  */
  };
  typedef enum slatokentype slatoken_kind_t;
#endif

/* Value type.  */
#if ! defined SLASTYPE && ! defined SLASTYPE_IS_DECLARED
union SLASTYPE
{
#line 62 "sla_tier.y"

    LEvent event;
    long   thr;
    LAttrs attrs;

#line 106 "gen_incr/sla_tier.tab.h"

};
typedef union SLASTYPE SLASTYPE;
# define SLASTYPE_IS_TRIVIAL 1
# define SLASTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined SLALTYPE && ! defined SLALTYPE_IS_DECLARED
typedef struct SLALTYPE SLALTYPE;
struct SLALTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define SLALTYPE_IS_DECLARED 1
# define SLALTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct slapstate slapstate;


int slapush_parse (slapstate *ps,
                  int pushed_char, SLASTYPE const *pushed_val, SLALTYPE *pushed_loc, void *ctx);

slapstate *slapstate_new (void);
void slapstate_delete (slapstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*slaprefix_callback) (slapstate *ps, slapstate *completed, SLASTYPE const *result);
void slapstate_set_prefix_callback (slapstate *ps, slaprefix_callback callback);


#endif /* !YY_SLA_GEN_INCR_SLA_TIER_TAB_H_INCLUDED  */
