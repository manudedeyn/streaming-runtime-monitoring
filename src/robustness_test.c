/*
 * robustness_test.c — Automated correctness and robustness suite.
 *
 * Exercises the streaming runtime against a fixed set of off-happy-path event
 * sequences and reports a pass/fail table. Each test case is structured as a
 * scenario name, an input event sequence, an expected outcome (success flow,
 * failure flow, parse rejection, etc.), and a verification routine.
 *
 * The output table is the artefact referenced by Section 9.2.2 of the thesis.
 * The intent is to convert the interactive-driver probes documented there
 * into reproducible evidence that the system behaves as claimed when fed
 * unknown event names, duplicate events, missing events, wrong-order events,
 * and the documented failure flows.
 *
 * Build:
 *   cl robustness_test.c stream_monitor.c mon_plugin.c generated\mon.tab.c
 */

#include "../include/stream_monitor_api.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>

/* ── Test case definition ───────────────────────────────────────────── */

typedef enum {
    EXP_ACCEPT_COMPLETED,    /* phrase reaches success outcome              */
    EXP_ACCEPT_CANCELLED,    /* phrase reaches a failure-flow outcome       */
    EXP_REJECT,              /* push returns STREAM_PUSH_REJECT             */
    EXP_DEAD_AFTER_REJECT,   /* further pushes silently discarded post-reject */
    EXP_NO_SNAPSHOT          /* prefix is valid but incomplete; no snapshot  */
} Expectation;

typedef struct TestCase {
    const char  *name;
    const char  *category;
    const char  *events[16];     /* null-terminated event sequence            */
    Expectation  expected;
    const char  *expected_status; /* for ACCEPT_* cases: "COMPLETED"/"CANCELLED" */
} TestCase;

/* ── The test cases ─────────────────────────────────────────────────── */

static const TestCase g_cases[] = {
    /* Happy path — sanity baseline. */
    {
        "happy_path_success",
        "happy-path",
        {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "INVENTORY_RESERVED",
         "SHIPMENT_CREATED", "ORDER_COMPLETED", NULL},
        EXP_ACCEPT_COMPLETED, "COMPLETED"
    },

    /* Failure flows — both set final_status to "CANCELLED" but with
       different boolean flags inside OrderAttrs (payment_failure vs
       inventory_failure). The JSON snapshot exposes only lastStatus, so
       the test verifies lastStatus="CANCELLED" for both. */
    {
        "failure_payment_failed",
        "failure-flow",
        {"ORDER_CREATED", "PAYMENT_FAILED", "ORDER_CANCELLED", NULL},
        EXP_ACCEPT_CANCELLED, "CANCELLED"
    },
    {
        "failure_inventory_unavailable",
        "failure-flow",
        {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "INVENTORY_UNAVAILABLE",
         "ORDER_CANCELLED", NULL},
        EXP_ACCEPT_CANCELLED, "CANCELLED"
    },

    /* Unknown event names — should reject. */
    {
        "unknown_event_at_start",
        "malformed",
        {"ORDER_FOOBAR", NULL},
        EXP_REJECT, NULL
    },
    {
        "unknown_event_mid_phrase",
        "malformed",
        {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "ORDER_FOOBAR", NULL},
        EXP_REJECT, NULL
    },

    /* Duplicate events — should reject. */
    {
        "duplicate_payment_authorized",
        "duplicate",
        {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "PAYMENT_AUTHORIZED", NULL},
        EXP_REJECT, NULL
    },
    {
        "duplicate_order_created",
        "duplicate",
        {"ORDER_CREATED", "ORDER_CREATED", NULL},
        EXP_REJECT, NULL
    },

    /* Missing events — should reject. */
    {
        "missing_payment",
        "missing",
        {"ORDER_CREATED", "INVENTORY_RESERVED", NULL},
        EXP_REJECT, NULL
    },
    {
        "missing_shipment",
        "missing",
        {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "INVENTORY_RESERVED",
         "ORDER_COMPLETED", NULL},
        EXP_REJECT, NULL
    },

    /* Wrong order — should reject. */
    {
        "wrong_order_payment_first",
        "wrong-order",
        {"PAYMENT_AUTHORIZED", "ORDER_CREATED", NULL},
        EXP_REJECT, NULL
    },
    {
        "wrong_order_completed_first",
        "wrong-order",
        {"ORDER_COMPLETED", NULL},
        EXP_REJECT, NULL
    },

    /* Incomplete prefix — should be MORE, no snapshot. */
    {
        "incomplete_after_one_event",
        "incomplete",
        {"ORDER_CREATED", NULL},
        EXP_NO_SNAPSHOT, NULL
    },
    {
        "incomplete_after_three_events",
        "incomplete",
        {"ORDER_CREATED", "PAYMENT_AUTHORIZED", "INVENTORY_RESERVED", NULL},
        EXP_NO_SNAPSHOT, NULL
    },
};

#define N_CASES (sizeof(g_cases) / sizeof(g_cases[0]))

/* ── Verification helpers ───────────────────────────────────────────── */

/* Pull "lastStatus" string field out of the JSON snapshot. Returns 1 if found,
   copies the value into out (null-terminated, truncated to out_sz). */
static int extract_status_field(const char *json, char *out, int out_sz)
{
    if (!json || !out || out_sz <= 0) return 0;
    const char *needle = "\"lastStatus\":\"";
    const char *p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    int i = 0;
    while (*p && *p != '"' && i < out_sz - 1) out[i++] = *p++;
    out[i] = '\0';
    return 1;
}

/* Run one case, return 1 if pass, 0 if fail. Writes a one-line summary
   to summary (printed by main below) and an observed-outcome string. */
static int run_case(const TestCase *tc, char *observed, int observed_sz)
{
    void *s = stream_session_create();
    if (!s) {
        snprintf(observed, observed_sz, "session_create failed");
        return 0;
    }

    int last_rc      = STREAM_PUSH_MORE;
    int got_snapshot = 0;
    int got_reject   = 0;
    int post_reject_more = 0;

    int n_events = 0;
    while (tc->events[n_events]) n_events++;

    for (int i = 0; i < n_events; i++) {
        int rc = stream_session_push_named(s, tc->events[i],
                                            "TEST-SUBJECT-1",
                                            1000 + (int64_t)i * 1000);
        last_rc = rc;
        if (rc == STREAM_PUSH_SNAPSHOT) got_snapshot = 1;
        if (rc == STREAM_PUSH_REJECT)   got_reject = 1;
    }

    /* If we rejected mid-phrase, push one more valid-looking event and confirm
       it's silently absorbed (STREAM_PUSH_MORE = subject already dead). */
    if (got_reject) {
        int rc = stream_session_push_named(s, "ORDER_COMPLETED",
                                            "TEST-SUBJECT-1", 99999);
        if (rc == STREAM_PUSH_MORE) post_reject_more = 1;
    }

    /* Read the JSON snapshot for status-field comparison on ACCEPT_* cases. */
    char status[32] = "";
    if (got_snapshot) {
        char buf[STREAM_SNAPSHOT_JSON_MAX];
        int n = stream_session_get_snapshot_json(s, buf, sizeof(buf));
        if (n > 0) extract_status_field(buf, status, sizeof(status));
    }

    stream_session_destroy(s);

    /* Categorise observed outcome. */
    const char *observed_kind = "unknown";
    if (got_snapshot) {
        if (strcmp(status, "COMPLETED") == 0) observed_kind = "ACCEPT_COMPLETED";
        else                                  observed_kind = "ACCEPT_CANCELLED";
    } else if (got_reject) {
        observed_kind = post_reject_more ? "DEAD_AFTER_REJECT" : "REJECT";
    } else if (last_rc == STREAM_PUSH_MORE) {
        observed_kind = "NO_SNAPSHOT";
    }
    snprintf(observed, observed_sz, "%s%s%s", observed_kind,
             status[0] ? "[" : "", status);
    if (status[0]) {
        int cur = (int)strlen(observed);
        if (cur < observed_sz - 1) {
            observed[cur]   = ']';
            observed[cur+1] = '\0';
        }
    }

    /* Evaluate pass/fail. */
    switch (tc->expected) {
        case EXP_ACCEPT_COMPLETED:
            return got_snapshot && !got_reject &&
                   strcmp(status, "COMPLETED") == 0;
        case EXP_ACCEPT_CANCELLED:
            return got_snapshot && !got_reject &&
                   (tc->expected_status == NULL ||
                    strcmp(status, tc->expected_status) == 0);
        case EXP_REJECT:
            return got_reject && !got_snapshot;
        case EXP_DEAD_AFTER_REJECT:
            return got_reject && post_reject_more;
        case EXP_NO_SNAPSHOT:
            return !got_snapshot && !got_reject && last_rc == STREAM_PUSH_MORE;
    }
    return 0;
}

/* Human-readable expected outcome string. */
static const char *exp_name(Expectation e) {
    switch (e) {
        case EXP_ACCEPT_COMPLETED:  return "ACCEPT_COMPLETED";
        case EXP_ACCEPT_CANCELLED:  return "ACCEPT_CANCELLED";
        case EXP_REJECT:            return "REJECT";
        case EXP_DEAD_AFTER_REJECT: return "DEAD_AFTER_REJECT";
        case EXP_NO_SNAPSHOT:       return "NO_SNAPSHOT";
    }
    return "?";
}

/* ── Entry point ────────────────────────────────────────────────────── */

int main(void)
{
    printf("============================================================\n");
    printf("  Automated robustness / correctness suite (order grammar)  \n");
    printf("============================================================\n\n");

    printf("%-3s %-12s %-32s %-18s %-22s %s\n",
           "##", "Category", "Case", "Expected", "Observed", "Result");
    printf("--- ------------ -------------------------------- "
           "------------------ ---------------------- ------\n");

    int passes = 0;
    int fails  = 0;

    /* Aggregate counts per category for the thesis table. */
    typedef struct { const char *cat; int total; int pass; } CatRow;
    CatRow rows[] = {
        {"happy-path",  0, 0},
        {"failure-flow",0, 0},
        {"malformed",   0, 0},
        {"duplicate",   0, 0},
        {"missing",     0, 0},
        {"wrong-order", 0, 0},
        {"incomplete",  0, 0},
    };
    const int n_rows = (int)(sizeof(rows) / sizeof(rows[0]));

    for (size_t i = 0; i < N_CASES; i++) {
        char observed[64] = "";
        int  ok = run_case(&g_cases[i], observed, sizeof(observed));
        printf("%-3zu %-12s %-32s %-18s %-22s %s\n",
               i + 1,
               g_cases[i].category,
               g_cases[i].name,
               exp_name(g_cases[i].expected),
               observed,
               ok ? "PASS" : "FAIL");
        if (ok) passes++; else fails++;

        for (int r = 0; r < n_rows; r++) {
            if (strcmp(rows[r].cat, g_cases[i].category) == 0) {
                rows[r].total++;
                if (ok) rows[r].pass++;
            }
        }
    }

    printf("\nSummary by category:\n");
    printf("  %-14s %5s / %-5s\n", "Category", "Pass", "Total");
    printf("  -------------- ----- - -----\n");
    for (int r = 0; r < n_rows; r++) {
        if (rows[r].total == 0) continue;
        printf("  %-14s %5d / %-5d\n", rows[r].cat, rows[r].pass, rows[r].total);
    }
    printf("\nTotal: %d/%zu passed, %d failed\n", passes, N_CASES, fails);
    printf("\nROBUSTNESS_SUMMARY total=%zu passes=%d fails=%d\n",
           N_CASES, passes, fails);

    return fails ? 1 : 0;
}
