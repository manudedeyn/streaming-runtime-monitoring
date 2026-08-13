/*
 * trace_runtime_demo.c — drive the distributed-trace grammar through the
 * SAME grammar-agnostic runtime (stream_monitor.c) and external ABI
 * (stream_monitor_api.h) used by the order grammar and the Azure host.
 *
 * This is the proof that the runtime is genuinely grammar-agnostic: it links
 * stream_monitor.c + trace_plugin.c (instead of mon_plugin.c) with no other
 * change, and monitors long-phrase traces through stream_session_push_named.
 *
 * Build (static, macOS/Linux):
 *   clang -O2 -DSTREAM_MONITOR_STATIC -D'__declspec(a)=' -I include -I generated \
 *     src/stream_monitor.c src/trace_plugin.c generated/trace.tab.c \
 *     src/trace_runtime_demo.c -o trace_demo
 */
#include "../include/stream_monitor_api.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

int main(void) {
    void *session = stream_session_create();
    if (!session) { fprintf(stderr, "session create failed\n"); return 1; }

    const int   N_TRACES = 50;
    int detected = 0, rejected = 0;
    long total_spans_sent = 0;

    for (int t = 0; t < N_TRACES; t++) {
        char id[64];
        snprintf(id, sizeof id, "TRACE-%04d", t);

        /* variable-length traces: 10..~200 spans -> genuinely long phrases */
        int spans = 10 + (t * 37) % 191;
        /* duration 500..5000 ms so a realistic minority breach the 2000ms SLA */
        long long dur = 500 + (t * 613) % 4500;
        long long t0  = (long long)t * 1000000LL;

        int rc = stream_session_push_named(session, "TRACE_START", id, t0);
        for (int s = 0; s < spans; s++) {
            const char *name = (s % 10 == 0) ? "SPAN_ERROR" : "SPAN_OK";
            long long ts = t0 + (long long)(s + 1) * dur / (spans + 1);
            rc = stream_session_push_named(session, name, id, ts);
            total_spans_sent++;
        }
        rc = stream_session_push_named(session, "TRACE_END", id, t0 + dur);

        if (rc == STREAM_PUSH_SNAPSHOT) detected++;
        else if (rc == STREAM_PUSH_REJECT) rejected++;
    }

    char json[STREAM_SNAPSHOT_JSON_MAX];
    int n = stream_session_get_snapshot_json(session, json, sizeof json);

    printf("=== Distributed-trace grammar through the grammar-agnostic runtime ===\n");
    printf("Runtime  : stream_monitor.c (UNCHANGED) + trace_plugin.c + generated trace parser\n");
    printf("ABI      : stream_session_create / push_named / get_snapshot_json\n");
    printf("Traces   : %d   spans sent: %ld   (variable 10..200 spans/trace)\n",
           N_TRACES, total_spans_sent);
    printf("Detected : %d / %d trace boundaries   rejects: %d   (%s)\n",
           detected, N_TRACES, rejected,
           (detected == N_TRACES && rejected == 0) ? "OK" : "CHECK");
    printf("Aggregate JSON (%d bytes):\n  %s\n", n, n > 0 ? json : "(empty)");

    stream_session_destroy(session);
    return (detected == N_TRACES && rejected == 0) ? 0 : 1;
}
