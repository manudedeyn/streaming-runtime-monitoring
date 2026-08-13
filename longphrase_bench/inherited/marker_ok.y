/* HARD-half, WORKS: inherited value propagated DOWN via an explicit mid-rule
 * action (a marker nonterminal), not via adjacency. The marker stages the
 * threshold so the `checks` list can read it as $0. */
%code requires {
typedef struct E { long long ts; long value; } E;
typedef struct A { long threshold; int checks; int breaches; int complete; } A;
typedef struct C { int suppress_output; A latest; } C;
typedef struct MKOLTYPE MKOLTYPE;
void mkoerror(MKOLTYPE*, void*, const char*);
}
%code { #include <stdio.h>
#include <string.h>
void mkoerror(MKOLTYPE*l,void*c,const char*m){(void)l;(void)c;(void)m;} }
%define api.pure full
%define api.push-pull push
%define api.prefix {mko}
%locations
%parse-param { void *ctx }
%lex-param   { void *ctx }
%union { E event; long thr; A attrs; }
%token <event> TIER MEASURE SESSION_END
%type <event> check
%type <attrs> checks session
%start session
%%
session : TIER { $<thr>$ = $1.value; } checks SESSION_END
        { $$ = $3; $$.threshold = $<thr>2; $$.complete = 1; if (ctx) ((C*)ctx)->latest = $$; } ;
check  : MEASURE { $$ = $1; } ;
checks : check               { long thr=$<thr>0; memset(&$$,0,sizeof($$)); $$.checks=1; $$.breaches=($1.value>thr)?1:0; }
       | checks check        { long thr=$<thr>0; $$=$1; $$.checks++; $$.breaches+=($2.value>thr)?1:0; } ;
%%
