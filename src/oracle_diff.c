/*
 * oracle_diff.c — Batch oracle vs streaming parser, field-by-field diff.
 *
 * The streaming parser computes per-phrase OrderAttrs by evaluating the
 * synthesised actions in mon.y as the LALR(1) push parser reduces. For the
 * correctness claim of the thesis to hold, those computed values must agree
 * with what a batch-mode reference parser would produce on the same input.
 *
 * This file is that reference. compute_oracle_attrs() inspects an event
 * sequence directly --- without going through Bison --- and produces an
 * OrderAttrs value that matches what mon.y's grammar actions would compute
 * given the same input. The oracle does not use the parser at all, so it
 * cannot share any bugs with the streaming parser: any divergence between
 * the two indicates a real disagreement.
 *
 * Test loop: for every test case (one per documented flow plus malformed
 * inputs), drive the streaming session, drive the oracle, and compare
 * the resulting OrderAttrs field-by-field. Report a per-field diff table
 * and an overall pass count.
 *
 * Build:
 *   cl oracle_diff.c stream_monitor.c mon_plugin.c generated/mon.tab.c
 */

#include "../include/stream_monitor_api.h"
#include "../generated/mon.tab.h"   /* OrderAttrs definition */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

/* ── Oracle: hand-coded reference attribute evaluator ───────────────── */
/*
 * The oracle is a state machine over the event sequence. Each event
 * transitions the oracle through the same states that the Bison-generated
 * parser would traverse; on phrase completion the oracle writes the same
 * fields that mon.y's grammar actions would write. The state machine
 * mirrors the grammar productions one-for-one:
 *
 *   order  : ORDER_CREATED success_flow
 *          | ORDER_CREATED payment_failure_flow
 *          | ORDER_CREATED inventory_failure_flow
 *
 *   success_flow : PAYMENT_AUTHORIZED INVENTORY_RESERVED
 *                  SHIPMENT_CREATED ORDER_COMPLETED
 *   payment_failure_flow : PAYMENT_FAILED ORDER_CANCELLED
 *   inventory_failure_flow : PAYMENT_AUTHORIZED INVENTORY_UNAVAILABLE
 *                            ORDER_CANCELLED
 *
 * If the input does not derive 'order', the oracle returns 0 and the
 * OrderAttrs are left empty (matching the streaming parser's behaviour
 * of not writing latest_order on rejected sequences).
 */
typedef enum {
    O_INIT,
    O_AFTER_CREATED,           /* saw ORDER_CREATED */
    O_AFTER_AUTHORIZED,        /* saw ORDER_CREATED PAYMENT_AUTHORIZED */
    O_AFTER_RESERVED,          /* saw ..., INVENTORY_RESERVED */
    O_AFTER_SHIPPED,           /* saw ..., SHIPMENT_CREATED */
    O_AFTER_PAY_FAILED,        /* saw ORDER_CREATED PAYMENT_FAILED */
    O_AFTER_INV_UNAVAILABLE,   /* saw ..., INVENTORY_UNAVAILABLE */
    O_DEAD                      /* parse error */
} OracleState;

/* Returns 1 if input was accepted and attrs populated; 0 otherwise. */
static int compute_oracle_attrs(const char **events, int n_events,
                                 const char *subject_id, int64_t base_ts,
                                 OrderAttrs *out)
{
    OracleState st = O_INIT;
    int64_t created_ts = 0;
    int64_t final_ts   = 0;
    int success           = 0;
    int payment_failure   = 0;
    int inventory_failure = 0;
    int cancelled         = 0;
    const char *final_status = "IN_PROGRESS";

    for (int i = 0; i < n_events; i++) {
        const char *ev = events[i];
        int64_t ts = base_ts + (int64_t)i * 1000LL;

        switch (st) {
        case O_INIT:
            if (strcmp(ev, "ORDER_CREATED") == 0) {
                created_ts = ts;
                st = O_AFTER_CREATED;
            } else st = O_DEAD;
            break;
        case O_AFTER_CREATED:
            if (strcmp(ev, "PAYMENT_AUTHORIZED") == 0) st = O_AFTER_AUTHORIZED;
            else if (strcmp(ev, "PAYMENT_FAILED") == 0) st = O_AFTER_PAY_FAILED;
            else st = O_DEAD;
            break;
        case O_AFTER_AUTHORIZED:
            if (strcmp(ev, "INVENTORY_RESERVED") == 0) st = O_AFTER_RESERVED;
            else if (strcmp(ev, "INVENTORY_UNAVAILABLE") == 0) st = O_AFTER_INV_UNAVAILABLE;
            else st = O_DEAD;
            break;
        case O_AFTER_RESERVED:
            if (strcmp(ev, "SHIPMENT_CREATED") == 0) st = O_AFTER_SHIPPED;
            else st = O_DEAD;
            break;
        case O_AFTER_SHIPPED:
            if (strcmp(ev, "ORDER_COMPLETED") == 0) {
                final_ts = ts;
                success  = 1;
                final_status = "COMPLETED";
                st = O_INIT;   /* accepted: re-entered initial */
                goto accept;
            } else st = O_DEAD;
            break;
        case O_AFTER_PAY_FAILED:
            if (strcmp(ev, "ORDER_CANCELLED") == 0) {
                final_ts = ts;
                payment_failure = 1;
                cancelled       = 1;
                final_status = "CANCELLED";
                st = O_INIT;
                goto accept;
            } else st = O_DEAD;
            break;
        case O_AFTER_INV_UNAVAILABLE:
            if (strcmp(ev, "ORDER_CANCELLED") == 0) {
                final_ts = ts;
                inventory_failure = 1;
                cancelled         = 1;
                final_status = "CANCELLED";
                st = O_INIT;
                goto accept;
            } else st = O_DEAD;
            break;
        case O_DEAD:
            return 0;
        }
        if (st == O_DEAD) return 0;
    }
    return 0;   /* incomplete prefix, no acceptance */

accept:
    memset(out, 0, sizeof(*out));
    strncpy(out->order_id, subject_id, sizeof(out->order_id) - 1);
    out->created_ts = created_ts;
    out->final_ts   = final_ts;
    out->success           = success;
    out->payment_failure   = payment_failure;
    out->inventory_failure = inventory_failure;
    out->cancelled         = cancelled;
    strncpy(out->final_status, final_status, sizeof(out->final_status) - 1);
    if (created_ts > 0 && final_ts > 0) {
        out->duration_seconds = (double)(final_ts - created_ts) / 1000.0;
        out->sla_breached     = (out->duration_seconds > 120.0) ? 1 : 0;
    }
    return 1;
}

/* ── Drive the streaming parser and extract OrderAttrs ──────────────── */
/*
 * The streaming parser writes OrderAttrs into the per-subject context; we
 * cannot reach into that context from outside the DLL, so we read the
 * relevant fields from the JSON snapshot. The five fields exposed by the
 * snapshot (final_status, duration_seconds, sla_breached, success/cancel
 * indicators via counters) are sufficient to verify oracle equivalence on
 * the observable attributes.
 *
 * This is one of the construct-validity caveats noted in Thesis Chapter 10:
 * only the externally observable subset of OrderAttrs can be compared via
 * this oracle. A stricter test would expose the full OrderAttrs through an
 * additional debug-only API entry point.
 */
typedef struct StreamingResult {
    int  accepted;            /* did we get a SNAPSHOT? */
    int  rejected;            /* did we get a REJECT?   */
    char last_status[32];
    double last_duration_seconds;
    int  last_sla_breached;
    int  total_phrases;
    int  completed_orders;
    int  cancelled_orders;
    int  payment_failures;
    int  inventory_failures;
} StreamingResult;

static int parse_int_field(const char *json, const char *key, int *out)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char *p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    *out = atoi(p);
    return 1;
}

static int parse_double_field(const char *json, const char *key, double *out)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char *p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    *out = atof(p);
    return 1;
}

static int parse_bool_field(const char *json, const char *key, int *out)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char *p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    *out = (strncmp(p, "true", 4) == 0) ? 1 : 0;
    return 1;
}

static int parse_string_field(const char *json, const char *key,
                               char *out, int out_sz)
{
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":\"", key);
    const char *p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    int i = 0;
    while (*p && *p != '"' && i < out_sz - 1) out[i++] = *p++;
    out[i] = '\0';
    return 1;
}

static void drive_streaming(const char **events, int n_events,
                             const char *subject_id, int64_t base_ts,
                             StreamingResult *out)
{
    memset(out, 0, sizeof(*out));
    void *s = stream_session_create();
    if (!s) return;

    for (int i = 0; i < n_events; i++) {
        int rc = stream_session_push_named(s, events[i], subject_id,
                                            base_ts + (int64_t)i * 1000LL);
        if (rc == STREAM_PUSH_SNAPSHOT) out->accepted = 1;
        if (rc == STREAM_PUSH_REJECT)   out->rejected = 1;
    }

    char json[STREAM_SNAPSHOT_JSON_MAX];
    int n = stream_session_get_snapshot_json(s, json, sizeof(json));
    if (n > 0) {
        parse_string_field(json, "lastStatus", out->last_status,
                           sizeof(out->last_status));
        parse_double_field(json, "lastDurationSeconds",
                           &out->last_duration_seconds);
        parse_bool_field(json, "lastSlaBreached", &out->last_sla_breached);
        parse_int_field(json, "totalPhrases",       &out->total_phrases);
        parse_int_field(json, "completedOrders",    &out->completed_orders);
        parse_int_field(json, "cancelledOrders",    &out->cancelled_orders);
        parse_int_field(json, "paymentFailures",    &out->payment_failures);
        parse_int_field(json, "inventoryFailures",  &out->inventory_failures);
    }
    stream_session_destroy(s);
}

/* ── Test cases ─────────────────────────────────────────────────────── */

typedef struct OracleCase {
    const char  *name;
    const char  *events[8];
    int          expect_accept;
} OracleCase;

static const OracleCase g_cases[] = {
    {"success_flow",
     {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "INVENTORY_RESERVED",
      "SHIPMENT_CREATED", "ORDER_COMPLETED", NULL}, 1},
    {"payment_failure_flow",
     {"ORDER_CREATED", "PAYMENT_FAILED", "ORDER_CANCELLED", NULL}, 1},
    {"inventory_failure_flow",
     {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "INVENTORY_UNAVAILABLE",
      "ORDER_CANCELLED", NULL}, 1},
    {"reject_missing_payment",
     {"ORDER_CREATED", "INVENTORY_RESERVED", NULL}, 0},
    {"reject_wrong_first",
     {"PAYMENT_AUTHORIZED", "ORDER_CREATED", NULL}, 0},
};

#define N_ORACLE_CASES (sizeof(g_cases) / sizeof(g_cases[0]))

/* ── Field-by-field comparison ──────────────────────────────────────── */

/* Returns number of mismatching fields. Each mismatch is printed. */
static int diff_fields(const char *test_name,
                       const OrderAttrs *oracle,
                       const StreamingResult *stream)
{
    int mismatches = 0;

    /* Compare lastStatus (string) */
    if (strcmp(oracle->final_status, stream->last_status) != 0) {
        printf("    [DIFF] %s: final_status oracle=%-12s stream=%-12s\n",
               test_name, oracle->final_status, stream->last_status);
        mismatches++;
    }

    /* Compare duration */
    if (oracle->duration_seconds != stream->last_duration_seconds) {
        printf("    [DIFF] %s: duration_seconds oracle=%.3f stream=%.3f\n",
               test_name, oracle->duration_seconds,
               stream->last_duration_seconds);
        mismatches++;
    }

    /* Compare sla_breached */
    if (oracle->sla_breached != stream->last_sla_breached) {
        printf("    [DIFF] %s: sla_breached oracle=%d stream=%d\n",
               test_name, oracle->sla_breached, stream->last_sla_breached);
        mismatches++;
    }

    /* Aggregate counters: only the matching flag in {success, cancelled,
       payment_failure, inventory_failure} should increment its counter
       by 1 after one accepted phrase. */
    int expected_completed   = oracle->success            ? 1 : 0;
    int expected_cancelled   = oracle->cancelled          ? 1 : 0;
    int expected_pay_fail    = oracle->payment_failure    ? 1 : 0;
    int expected_inv_fail    = oracle->inventory_failure  ? 1 : 0;

    if (stream->completed_orders != expected_completed) {
        printf("    [DIFF] %s: completed_orders oracle=%d stream=%d\n",
               test_name, expected_completed, stream->completed_orders);
        mismatches++;
    }
    if (stream->cancelled_orders != expected_cancelled) {
        printf("    [DIFF] %s: cancelled_orders oracle=%d stream=%d\n",
               test_name, expected_cancelled, stream->cancelled_orders);
        mismatches++;
    }
    if (stream->payment_failures != expected_pay_fail) {
        printf("    [DIFF] %s: payment_failures oracle=%d stream=%d\n",
               test_name, expected_pay_fail, stream->payment_failures);
        mismatches++;
    }
    if (stream->inventory_failures != expected_inv_fail) {
        printf("    [DIFF] %s: inventory_failures oracle=%d stream=%d\n",
               test_name, expected_inv_fail, stream->inventory_failures);
        mismatches++;
    }

    return mismatches;
}

int main(void)
{
    printf("============================================================\n");
    printf("  Batch oracle vs streaming parser, field-by-field diff     \n");
    printf("============================================================\n\n");

    int total_pass = 0;
    int total_fail = 0;
    int total_diffs = 0;

    for (size_t i = 0; i < N_ORACLE_CASES; i++) {
        const OracleCase *tc = &g_cases[i];
        int n = 0;
        while (tc->events[n]) n++;

        OrderAttrs oracle_attrs;
        memset(&oracle_attrs, 0, sizeof(oracle_attrs));
        strcpy(oracle_attrs.final_status, "IN_PROGRESS");

        int oracle_ok = compute_oracle_attrs(tc->events, n, "ORACLE-1",
                                              5000, &oracle_attrs);

        StreamingResult sr;
        drive_streaming(tc->events, n, "ORACLE-1", 5000, &sr);

        int both_accept = oracle_ok && sr.accepted;
        int both_reject = !oracle_ok && (sr.rejected || !sr.accepted);

        printf("  Case: %s\n", tc->name);
        printf("    oracle_accepted=%d streaming_accepted=%d streaming_rejected=%d\n",
               oracle_ok, sr.accepted, sr.rejected);

        if (oracle_ok != tc->expect_accept) {
            printf("    [BUG] oracle disagrees with test fixture expectation\n");
            total_fail++;
            continue;
        }
        if (sr.accepted != tc->expect_accept) {
            printf("    [DIFF] acceptance mismatch (expected=%d)\n",
                   tc->expect_accept);
            total_fail++;
            continue;
        }

        if (both_accept) {
            int diffs = diff_fields(tc->name, &oracle_attrs, &sr);
            total_diffs += diffs;
            if (diffs == 0) {
                printf("    [OK]  oracle == streaming on all compared fields\n");
                total_pass++;
            } else {
                total_fail++;
            }
        } else if (both_reject) {
            printf("    [OK]  both rejected\n");
            total_pass++;
        } else {
            printf("    [DIFF] mixed outcome\n");
            total_fail++;
        }
        printf("\n");
    }

    printf("Total: %d cases, %d pass, %d fail (%d field diffs)\n",
           (int)N_ORACLE_CASES, total_pass, total_fail, total_diffs);
    printf("\nORACLE_SUMMARY total=%zu pass=%d fail=%d field_diffs=%d\n",
           N_ORACLE_CASES, total_pass, total_fail, total_diffs);

    return total_fail ? 1 : 0;
}
