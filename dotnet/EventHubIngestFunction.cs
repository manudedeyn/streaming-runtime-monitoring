using System.Text.Json;
using Microsoft.Azure.Functions.Worker;
using Microsoft.Extensions.Logging;

namespace StreamMonitor;

/// <summary>
/// Event Hub triggered function — receives batches of stream events and
/// enqueues them directly into the StreamWorkerService channel.
///
/// Grammar-agnostic: the event type string is forwarded as-is to the worker,
/// which passes it to the DLL for token resolution.
///
/// Message body must be a JSON StreamEventMessage:
///   { "subjectId": "...", "eventType": "...", "timestampMs": 0 }
///
/// Publish with partitionKey = subjectId for ordered delivery per subject.
/// </summary>
public class EventHubIngestFunction
{
    private static readonly JsonSerializerOptions JsonOpts = new()
    {
        PropertyNameCaseInsensitive = true
    };

    private readonly StreamWorkerService             _worker;
    private readonly ILogger<EventHubIngestFunction> _log;

    public EventHubIngestFunction(
        StreamWorkerService             worker,
        ILogger<EventHubIngestFunction> log)
    {
        _worker = worker;
        _log    = log;
    }

    [Function("IngestEventHub")]
    public void Run(
        [EventHubTrigger("stream-events",
            Connection    = "EventHubConnection",
            ConsumerGroup = "$Default")]
        string[] messages)
    {
        foreach (var json in messages)
        {
            StreamEventMessage? ev;
            try   { ev = JsonSerializer.Deserialize<StreamEventMessage>(json, JsonOpts); }
            catch
            {
                _log.LogWarning("Skipping unparseable Event Hub message: {Json}", json);
                continue;
            }

            if (ev is null || string.IsNullOrWhiteSpace(ev.SubjectId) ||
                string.IsNullOrWhiteSpace(ev.EventType))
            {
                _log.LogWarning("Skipping incomplete event: {Json}", json);
                continue;
            }

            _worker.Enqueue(ev);
            _log.LogInformation("Enqueued {EventType}/{SubjectId} from Event Hub",
                ev.EventType, ev.SubjectId);
        }
    }
}
