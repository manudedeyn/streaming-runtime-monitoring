/*
 * main.c — Order-grammar test driver for the streaming monitor DLL.
 *
 * Demonstrates the generic stream_monitor_api using the order log grammar.
 * Events are fed one per line; the driver calls stream_session_push_named
 * with canonical event names and prints the JSON snapshot on each completion.
 *
 * Usage: pipe or type events one per line:
 *   created             <subject_id> <ts_ms>
 *   payment_authorized  <subject_id> <ts_ms>
 *   payment_failed      <subject_id> <ts_ms>
 *   inventory_reserved  <subject_id> <ts_ms>
 *   inventory_unavail   <subject_id> <ts_ms>
 *   shipment_created    <subject_id> <ts_ms>
 *   completed           <subject_id> <ts_ms>
 *   cancelled           <subject_id> <ts_ms>
 *   snapshot            — print current JSON snapshot
 *   reset               — destroy and recreate the session
 *
 * Example (two orders: success then payment failure):
 *   created             ORD-1 1000
 *   payment_authorized  ORD-1 1200
 *   inventory_reserved  ORD-1 1400
 *   shipment_created    ORD-1 1600
 *   completed           ORD-1 6000
 *   created             ORD-2 7000
 *   payment_failed      ORD-2 7300
 *   cancelled           ORD-2 7300
 *   snapshot
 */

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "../include/stream_monitor_api.h"

/* Map short interactive verbs to canonical grammar event names */
static const char *verb_to_event_name(const char *verb) {
    if (strcmp(verb, "created")             == 0) return "ORDER_CREATED";
    if (strcmp(verb, "payment_authorized")  == 0) return "PAYMENT_AUTHORIZED";
    if (strcmp(verb, "payment_failed")      == 0) return "PAYMENT_FAILED";
    if (strcmp(verb, "inventory_reserved")  == 0) return "INVENTORY_RESERVED";
    if (strcmp(verb, "inventory_unavail")   == 0) return "INVENTORY_UNAVAILABLE";
    if (strcmp(verb, "shipment_created")    == 0) return "SHIPMENT_CREATED";
    if (strcmp(verb, "completed")           == 0) return "ORDER_COMPLETED";
    if (strcmp(verb, "cancelled")           == 0) return "ORDER_CANCELLED";
    return NULL;
}

static void print_snapshot(void *session) {
    char buf[STREAM_SNAPSHOT_JSON_MAX];
    int n = stream_session_get_snapshot_json(session, buf, sizeof(buf));
    if (n <= 0) {
        printf("  (no completed phrase yet)\n");
        return;
    }
    printf("  snapshot: %s\n", buf);
}

static void *session = NULL;

static void reset_session(void) {
    stream_session_destroy(session);
    session = stream_session_create();
    printf("\n--- session reset ---\n");
    printf("events: created  payment_authorized  payment_failed\n");
    printf("        inventory_reserved  inventory_unavail\n");
    printf("        shipment_created  completed  cancelled\n");
    printf("commands: snapshot  reset\n\n");
}

int main(void) {
    printf("Streaming monitor — order log grammar.\n");
    reset_session();

    char line[256];

    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0') continue;

        if (strcmp(line, "reset") == 0)    { reset_session(); continue; }
        if (strcmp(line, "snapshot") == 0) { print_snapshot(session); continue; }

        if (!session) {
            printf("  (session is dead — type 'reset')\n");
            continue;
        }

        char verb[64] = {0}, sid[64] = {0};
        long long ts = 0;

        if (sscanf(line, "%63s %63s %lld", verb, sid, &ts) < 3) {
            printf("  usage: <event> <subject_id> <timestamp_ms>  |  snapshot  |  reset\n");
            continue;
        }

        const char *event_name = verb_to_event_name(verb);
        if (!event_name) { printf("  unknown event '%s'\n", verb); continue; }

        int rc = stream_session_push_named(session, event_name, sid, (int64_t)ts);

        switch (rc) {
            case STREAM_PUSH_SNAPSHOT:
                printf("  -- SNAPSHOT (phrase complete)\n");
                print_snapshot(session);
                break;
            case STREAM_PUSH_MORE:
                printf("  -- more input needed\n");
                break;
            case STREAM_PUSH_REJECT:
                printf("  => REJECT (parse error — type 'reset')\n");
                stream_session_destroy(session);
                session = NULL;
                break;
        }
    }

    stream_session_destroy(session);
    return 0;
}
