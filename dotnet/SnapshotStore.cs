namespace StreamMonitor;

/// <summary>
/// Thread-safe singleton holding the latest attribute snapshot produced by
/// the streaming parser.  Written only by StreamWorkerService (single writer);
/// read by HTTP functions (multiple readers).
///
/// Uses a volatile reference swap so readers always see a fully-consistent
/// record — never a half-updated state.
/// </summary>
public sealed class SnapshotStore
{
    private volatile SnapshotState _current = new(null, 0, 0);

    public SnapshotState Current => _current;

    public void Update(string json, int completions, int eventsReceived)
        => _current = new SnapshotState(json, completions, eventsReceived);

    public void Reset()
        => _current = new SnapshotState(null, 0, 0);
}

/// <param name="Json">Raw JSON string from the DLL, or null before the first phrase.</param>
/// <param name="Completions">Number of complete phrases recognised so far.</param>
/// <param name="EventsReceived">Total events pushed to the parser since last reset.</param>
public record SnapshotState(string? Json, int Completions, int EventsReceived);
