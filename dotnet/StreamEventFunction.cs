using System.Net;
using System.Text.Json;
using Microsoft.Azure.Functions.Worker;
using Microsoft.Azure.Functions.Worker.Http;
using Microsoft.Extensions.Logging;

namespace StreamMonitor;

/// <summary>
/// HTTP-triggered functions for the streaming monitor.
///
/// Events are enqueued directly into the in-process StreamWorkerService
/// channel — no Durable Entity, no replay, no serialisation overhead.
/// The live parser session is O(1) per event.
///
/// POST /api/stream-event
///   Body: { "subjectId": "...", "eventType": "...", "timestampMs": 0 }
///   Returns 202.
///
/// GET /api/stream-snapshot
///   Returns the latest snapshot JSON from SnapshotStore, or 404 until
///   the first complete phrase has been recognised.
///
/// POST /api/stream-reset
///   Resets the parser session to a clean state.  Use between demo runs.
///   Returns 202.
/// </summary>
public class StreamEventFunction
{
    private static readonly JsonSerializerOptions JsonOpts = new()
    {
        PropertyNameCaseInsensitive = true,
        WriteIndented = true
    };

    private readonly StreamWorkerService          _worker;
    private readonly SnapshotStore                _store;
    private readonly ILogger<StreamEventFunction> _log;

    public StreamEventFunction(
        StreamWorkerService          worker,
        SnapshotStore                store,
        ILogger<StreamEventFunction> log)
    {
        _worker = worker;
        _store  = store;
        _log    = log;
    }

    [Function("PostStreamEvent")]
    public async Task<HttpResponseData> PostEvent(
        [HttpTrigger(AuthorizationLevel.Function, "post", Route = "stream-event")]
        HttpRequestData req)
    {
        StreamEventMessage? ev;
        try
        {
            ev = await JsonSerializer.DeserializeAsync<StreamEventMessage>(
                req.Body, JsonOpts);
        }
        catch
        {
            return req.CreateResponse(HttpStatusCode.BadRequest);
        }

        if (ev is null || string.IsNullOrWhiteSpace(ev.SubjectId) ||
            string.IsNullOrWhiteSpace(ev.EventType))
            return req.CreateResponse(HttpStatusCode.BadRequest);

        _worker.Enqueue(ev);

        _log.LogInformation("Enqueued {EventType} for subject {SubjectId}",
            ev.EventType, ev.SubjectId);

        var response = req.CreateResponse(HttpStatusCode.Accepted);
        response.Headers.Add("Content-Type", "application/json");
        await response.WriteStringAsync(JsonSerializer.Serialize(new
        {
            status    = "ACCEPTED",
            subjectId = ev.SubjectId,
            eventType = ev.EventType,
            pollUrl   = "/api/stream-snapshot"
        }, JsonOpts));
        return response;
    }

    [Function("GetStreamSnapshot")]
    public async Task<HttpResponseData> GetSnapshot(
        [HttpTrigger(AuthorizationLevel.Function, "get", Route = "stream-snapshot")]
        HttpRequestData req)
    {
        var state = _store.Current;

        if (state.Json is null)
            return req.CreateResponse(HttpStatusCode.NotFound);

        var response = req.CreateResponse(HttpStatusCode.OK);
        response.Headers.Add("Content-Type", "application/json");

        // Embed the DLL's opaque snapshot JSON directly — no schema knowledge needed.
        using var doc = JsonDocument.Parse(state.Json);
        await response.WriteStringAsync(JsonSerializer.Serialize(new
        {
            completionsRecognised = state.Completions,
            eventsReceived        = state.EventsReceived,
            snapshot              = doc.RootElement
        }, JsonOpts));
        return response;
    }

    [Function("ResetStream")]
    public async Task<HttpResponseData> ResetStream(
        [HttpTrigger(AuthorizationLevel.Function, "post", Route = "stream-reset")]
        HttpRequestData req)
    {
        _worker.Reset();
        _log.LogInformation("Stream reset requested via HTTP");

        var response = req.CreateResponse(HttpStatusCode.Accepted);
        response.Headers.Add("Content-Type", "application/json");
        await response.WriteStringAsync("{\"status\":\"RESET_QUEUED\"}");
        return response;
    }
}
