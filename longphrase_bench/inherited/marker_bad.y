/* HARD-half, CONFLICT: two branches need different inherited setup but share
 * a leading token, so the mid-rule (marker) decision is undecidable on one
 * lookahead -> classic shift/reduce conflict. */
%define api.prefix {mkb}
%token OPEN CLOSE EVENT
%start block
%%
block : { /* inherited setup for strict mode */ } OPEN body CLOSE
      | OPEN body CLOSE ;
body  : EVENT | body EVENT ;
%%
