using System.Threading.Channels;
using Microsoft.ApplicationInsights;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;

namespace StreamMonitor;

/// <summary>
/// Background service that owns a single live StreamParserSession for the
/// lifetime of the process.
///
/// Events are delivered via an in-process Channel (the single-reader,
/// unbounded variant).  Null is used as a reset sentinel: the current
/// session is disposed, a fresh one is created, and the snapshot store is
/// cleared.
///
/// This replaces the Durable Entity + full-replay pattern.  Each event is
/// processed in O(1) by the push-parser; no event log is retained.
///
/// Threading: ExecuteAsync owns exclusive access to the session.  Channel
/// writes from HTTP functions and the Event Hub trigger are thread-safe.
/// </summary>
public sealed class StreamWorkerService : BackgroundService
{
    // null = reset sentinel
    private readonly Channel<StreamEventMessage?> _queue;
    private readonly SnapshotStore                _store;
    private readonly TelemetryClient              _telemetry;
    private readonly ILogger<StreamWorkerService> _log;

    public StreamWorkerService(
        SnapshotStore                store,
        TelemetryClient              telemetry,
        ILogger<StreamWorkerService> log)
    {
        _store     = store;
        _telemetry = telemetry;
        _log       = log;
        _queue     = Channel.CreateUnbounded<StreamEventMessage?>(
            new UnboundedChannelOptions { SingleReader = true });
    }

    /// <summary>Enqueue one event for processing. Thread-safe.</summary>
    public void Enqueue(StreamEventMessage msg) => _queue.Writer.TryWrite(msg);

    /// <summary>
    /// Reset the parser to a clean state.  All events received after this
    /// call are processed by a new session; the snapshot store is cleared.
    /// Thread-safe.
    /// </summary>
    public void Reset() => _queue.Writer.TryWrite(null);

    protected override async Task ExecuteAsync(CancellationToken stoppingToken)
    {
        _log.LogInformation(
            "StreamWorkerService started — live parser session active (no replay)");

        var session        = new StreamParserSession();
        int eventsReceived = 0;
        int completions    = 0;
        bool dead          = false;   // true only after a catastrophic session-level error

        try
        {
            while (await _queue.Reader.WaitToReadAsync(stoppingToken))
            {
                while (_queue.Reader.TryRead(out var msg))
                {
                    // ── Reset sentinel ──────────────────────────────────────
                    if (msg is null)
                    {
                        session.Dispose();
                        session        = new StreamParserSession();
                        eventsReceived = 0;
                        completions    = 0;
                        dead           = false;
                        _store.Reset();
                        _telemetry.TrackEvent("StreamReset");
                        _log.LogInformation("Parser session reset");
                        continue;
                    }

                    // ── Dead session: discard until reset ───────────────────
                    // (Only set when the grammar itself is irrecoverably broken,
                    //  not on per-subject rejects which the DLL handles internally.)
                    if (dead)
                    {
                        _log.LogDebug(
                            "Discarding {EventType}/{SubjectId} (session dead — POST /api/stream-reset)",
                            msg.EventType, msg.SubjectId);
                        continue;
                    }

                    // ── Normal push ─────────────────────────────────────────
                    eventsReceived++;

                    var result = session.PushNamed(
                        msg.EventType, msg.SubjectId, msg.TimestampMs);

                    _log.LogDebug(
                        "Push [{N}] {EventType}/{SubjectId} ts={Ts}ms → {Result}",
                        eventsReceived, msg.EventType, msg.SubjectId,
                        msg.TimestampMs, result);

                    switch (result)
                    {
                        case StreamPushResult.Snapshot:
                            completions++;
                            var json = session.GetSnapshotJson();
                            if (json is not null)
                            {
                                _store.Update(json, completions, eventsReceived);
                                _log.LogInformation(
                                    "Phrase {N} recognised after {Ev} events total",
                                    completions, eventsReceived);

                                // Emit every numeric field in the snapshot as a
                                // custom metric.  The .NET layer never interprets
                                // field names — any grammar DLL works without changes.
                                try
                                {
                                    using var doc = System.Text.Json.JsonDocument.Parse(json);
                                    foreach (var prop in doc.RootElement.EnumerateObject())
                                        if (prop.Value.TryGetDouble(out double val))
                                            _telemetry.TrackMetric(prop.Name, val);
                                }
                                catch { /* malformed JSON — skip metrics */ }
                            }
                            break;

                        case StreamPushResult.Reject:
                            // Per-subject architecture: the DLL marks the individual
                            // subject dead internally. The session as a whole is still
                            // alive for all other subjects — do NOT set dead = true here.
                            _log.LogWarning(
                                "Parse REJECT on event [{N}] {EventType}/{SubjectId} — " +
                                "subject parser dead (other subjects unaffected).",
                                eventsReceived, msg.EventType, msg.SubjectId);
                            break;

                        // StreamPushResult.More — still waiting for more events
                    }
                }
            }
        }
        finally
        {
            session.Dispose();
            _log.LogInformation("StreamWorkerService stopped");
        }
    }

}
