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

#ifndef YY_MKO_GEN_INCR_MARKER_OK_TAB_H_INCLUDED
# define YY_MKO_GEN_INCR_MARKER_OK_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef MKODEBUG
# if defined YYDEBUG
#if YYDEBUG
#   define MKODEBUG 1
#  else
#   define MKODEBUG 0
#  endif
# else /* ! defined YYDEBUG */
#  define MKODEBUG 0
# endif /* ! defined YYDEBUG */
#endif  /* ! defined MKODEBUG */
#if MKODEBUG
extern int mkodebug;
#endif
/* "%code requires" blocks.  */
#line 4 "marker_ok.y"

typedef struct E { long long ts; long value; } E;
typedef struct A { long threshold; int checks; int breaches; int complete; } A;
typedef struct C { int suppress_output; A latest; } C;
typedef struct MKOLTYPE MKOLTYPE;
void mkoerror(MKOLTYPE*, void*, const char*);

#line 65 "gen_incr/marker_ok.tab.h"

/* Token kinds.  */
#ifndef MKOTOKENTYPE
# define MKOTOKENTYPE
  enum mkotokentype
  {
    MKOEMPTY = -2,
    MKOEOF = 0,                    /* "end of file"  */
    MKOerror = 256,                /* error  */
    MKOUNDEF = 257,                /* "invalid token"  */
    TIER = 258,                    /* TIER  */
    MEASURE = 259,                 /* MEASURE  */
    SESSION_END = 260              /* SESSION_END  */
  };
  typedef enum mkotokentype mkotoken_kind_t;
#endif

/* Value type.  */
#if ! defined MKOSTYPE && ! defined MKOSTYPE_IS_DECLARED
union MKOSTYPE
{
#line 20 "marker_ok.y"
 E event; long thr; A attrs; 

#line 90 "gen_incr/marker_ok.tab.h"

};
typedef union MKOSTYPE MKOSTYPE;
# define MKOSTYPE_IS_TRIVIAL 1
# define MKOSTYPE_IS_DECLARED 1
#endif

/* Location type.  */
#if ! defined MKOLTYPE && ! defined MKOLTYPE_IS_DECLARED
typedef struct MKOLTYPE MKOLTYPE;
struct MKOLTYPE
{
  int first_line;
  int first_column;
  int last_line;
  int last_column;
};
# define MKOLTYPE_IS_DECLARED 1
# define MKOLTYPE_IS_TRIVIAL 1
#endif




#ifndef YYPUSH_MORE_DEFINED
# define YYPUSH_MORE_DEFINED
enum { YYPUSH_MORE = 4 };
#endif

typedef struct mkopstate mkopstate;


int mkopush_parse (mkopstate *ps,
                  int pushed_char, MKOSTYPE const *pushed_val, MKOLTYPE *pushed_loc, void *ctx);

mkopstate *mkopstate_new (void);
void mkopstate_delete (mkopstate *ps);

/* Valid prefix detection callback.
   Called when the input parsed so far could be a complete valid sentence.
   Parameters:
     ps        - the original parser (unchanged, continues parsing)
     completed - the clone that accepted EOF (contains computed attributes)
     result    - pointer to top of clone's value stack (the final reduced value)
   Returns 0 to continue parsing, non-zero to abort (YYABORT).
   Note: The caller is responsible for deleting 'completed' after callback returns.  */
typedef int (*mkoprefix_callback) (mkopstate *ps, mkopstate *completed, MKOSTYPE const *result);
void mkopstate_set_prefix_callback (mkopstate *ps, mkoprefix_callback callback);


#endif /* !YY_MKO_GEN_INCR_MARKER_OK_TAB_H_INCLUDED  */
