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

#ifndef YY_PH_GEN_INCR_SESSION_TAB_H_INCLUDED
# define YY_PH_GEN_INCR_SESSION_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef PHDEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define PHDEBUG 1
#  else
#   define PHDEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define PHDEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined PHDEBUG */
#if PHDEBUG
extern int phdebug;
#endif
/* "%code requires" blocks.  */
#line 27 "session.y"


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


#line 78 "gen_incr/session.tab.h"

/* Token kinds.  */
#ifndef PHTOKENTYPE
# define PHTOKENTYPE
  enum phtokentype
  {
    PHEMPTY = -2,
    PHEOF = 0,                     /* "end of file"  */
    PHerror = 256,                 /* error  */
    PHUNDEF = 257,                 /* "invalid token"  */
    SESSION_START = 258,           /* SESSION_START  */
    ACTION = 259,                  /* ACTION  */
    SESSION_END = 260              /* SESSION_END  */
  };
  typedef enum phtokentype phtoken_kind_t;
#endif

/* Value type.  */
#if ! defined PHSTYPE && ! defined PHSTYPE_IS_DECLARED
union PHSTYPE
{
#line 66 "session.y"

    PhEvent event;
    PhAttrs attrs;
    long    count;

#line 106 "gen_incr/session.tab.h"

};
typedef union PHSTYPE PHSTYPE;
# define PHSTYPE_IS_TRIVIAL 1
# define PHSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined PHLTYPE && ! defined PHLTYPE_IS_DECLARED
typedef struct PHLTYPE PHLTYPE;
struct PHLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define PHLTYPE_IS_DECLARED 1
# define PHLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct phpstate phpstate;


int phpush_parse (phpstate *ps,
                  int pushed_char, PHSTYPE const *pushed_val, PHLTYPE *pushed_loc, void *ctx);

phpstate *phpstate_new (void);
void phpstate_delete (phpstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*phprefix_callback) (phpstate *ps, phpstate *completed, PHSTYPE const *result);
void phpstate_set_prefix_callback (phpstate *ps, phprefix_callback callback);


#endif /* !YY_PH_GEN_INCR_SESSION_TAB_H_INCLUDED  */
