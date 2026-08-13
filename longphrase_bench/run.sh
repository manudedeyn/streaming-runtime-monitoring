#!/usr/bin/env bash
#
# run.sh — generate both parsers from session.y, build the two drivers, and
# run the phrase-length sweep. Demonstrates where the speculative-clone
# (incremental) approach beats stock-Bison buffer-and-retry.
#
# Faithful to the thesis build: the "incremental" parser is generated with a
# modern bison 3.8.2 driving the project's CUSTOM skeleton
# (clean-bison/data/skeletons/yacc.c) — proven byte-for-byte equivalent
# (modulo version banner/comments) to the modified-bison output. The "stock"
# parser uses the same bison with its default skeleton.

set -euo pipefail
cd "$(dirname "$0")"

BISON="${BISON:-/opt/homebrew/opt/bison/bin/bison}"
SKELETON="${SKELETON:-/Users/manudedeyn/Projects/clean-bison/data/skeletons/yacc.c}"
CC="${CC:-clang}"
CFLAGS="-O2 -std=c11 -Wall"

mkdir -p gen_incr gen_stock bin results

echo "bison: $($BISON --version | head -1)"
echo "skeleton: $SKELETON"
echo

# ── 1. Generate parsers ───────────────────────────────────────────────────
echo "--- generating incremental parser (custom skeleton) ---"
"$BISON" -S "$SKELETON" -d -o gen_incr/session.tab.c session.y
grep -q phpstate_set_prefix_callback gen_incr/session.tab.h \
  && echo "    clone/callback API present: OK"

echo "--- generating stock parser (default skeleton) ---"
"$BISON" -d -o gen_stock/session.tab.c session.y
if grep -q phpstate_set_prefix_callback gen_stock/session.tab.h; then
  echo "    ERROR: stock parser unexpectedly has the clone API" >&2; exit 1
fi
echo "    stock parser has NO clone API (as expected): OK"
echo

# ── 2. Build drivers ──────────────────────────────────────────────────────
echo "--- building drivers ---"
$CC $CFLAGS -DMODE_INCREMENTAL -I gen_incr \
    bench_driver.c gen_incr/session.tab.c -o bin/bench_incremental
$CC $CFLAGS -DMODE_STOCK       -I gen_stock \
    bench_driver.c gen_stock/session.tab.c -o bin/bench_stock
echo "    built bin/bench_incremental and bin/bench_stock"
echo

# ── 3. Sweep ──────────────────────────────────────────────────────────────
EVENTS="${EVENTS:-100000}"
LENGTHS=(10 20 50 100 200 400 800)

OUT=results/sweep.txt
: > "$OUT"
echo "=== Long-phrase reparse-cost sweep (target ~${EVENTS} events per point) ===" | tee -a "$OUT"
echo "grammar: SESSION_START ACTION*(N-2) SESSION_END  (left-recursive, shallow stack)" | tee -a "$OUT"
echo | tee -a "$OUT"

for N in "${LENGTHS[@]}"; do
  ./bin/bench_incremental "$N" "$EVENTS" | tee -a "$OUT"
  ./bin/bench_stock       "$N" "$EVENTS" | tee -a "$OUT"
  echo | tee -a "$OUT"
done

echo "saved $OUT"
