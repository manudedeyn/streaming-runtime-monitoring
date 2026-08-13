namespace StreamMonitor;

// Inbound event payload — HTTP POST body or Event Hub message body.
// Grammar-agnostic: EventType is a raw string resolved by the DLL.
public record StreamEventMessage(
    string SubjectId,    // identifier of the monitored subject (e.g. order id)
    string EventType,    // canonical event name resolved by the DLL
    long   TimestampMs   // event timestamp in epoch milliseconds
);
