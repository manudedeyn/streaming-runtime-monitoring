using System.Diagnostics;
using System.Text.Json;
using Azure.Messaging.EventHubs;
using Azure.Messaging.EventHubs.Consumer;
using Azure.Messaging.EventHubs.Producer;
using StreamMonitor;

// ─────────────────────────────────────────────────────────────────────────
// End-to-end Event Hub monitoring pipeline (against the local EH emulator).
//
//   producer  --AMQP-->  Event Hub  --AMQP-->  consumer
//                                                  |
//                          StreamParserSession (P/Invoke) -> stream_monitor
//                                                  |
//                                          snapshot JSON (KPIs/SLA)
//
// Events are published with partitionKey = subjectId, so a subject's events
// arrive in order on one partition — the ordering the parser requires. The
// consumer feeds each event into the runtime and, on a completed phrase,
// measures ingestion-to-detection latency (EventData.EnqueuedTime -> now).
//
// Same Azure.Messaging.EventHubs SDK as a cloud deployment; the emulator
// differs only by the absent WAN hop.
// ─────────────────────────────────────────────────────────────────────────

// Connection string + hub come from the environment so the same harness runs
// against the local emulator OR a real cloud Event Hub without code changes.
//   EH_CONNECTION : namespace connection string (default = local emulator)
//   EH_NAME       : event hub name (default = stream-events)
string Conn = Environment.GetEnvironmentVariable("EH_CONNECTION") ??
    "Endpoint=sb://localhost;SharedAccessKeyName=RootManageSharedAccessKey;" +
    "SharedAccessKey=SAS_KEY_VALUE;UseDevelopmentEmulator=true;";
string Hub = Environment.GetEnvironmentVariable("EH_NAME") ?? "stream-events";
bool isCloud = !Conn.Contains("UseDevelopmentEmulator", StringComparison.OrdinalIgnoreCase);

const int  NUM_ORDERS = 200;        // <= 256 (session-map cap) distinct subjects

var rng = new Rng(0xC0FFEE);

// ── Build the orders (same realistic outcome mix as the in-process harness) ──
var orders = new List<(string Id, List<(string Name, long Ts)> Events)>(NUM_ORDERS);
int expSuccess = 0, expPayFail = 0, expInvFail = 0;
for (int s = 0; s < NUM_ORDERS; s++)
{
    string id = $"ORD-{s:D4}";
    int roll = rng.NextInt(100);
    Outcome o = roll < 80 ? Outcome.Success : roll < 92 ? Outcome.PaymentFail : Outcome.InventoryFail;
    long start = s * 1000L;
    long dur   = 5_000 + rng.NextInt(295_000);
    orders.Add((id, BuildSchedule(o, start, dur)));
    if (o == Outcome.Success) expSuccess++; else if (o == Outcome.PaymentFail) expPayFail++; else expInvFail++;
}
int totalEvents = orders.Sum(o => o.Events.Count);

Console.WriteLine("============================================================");
Console.WriteLine($"  Event Hub end-to-end monitoring pipeline ({(isCloud ? "AZURE CLOUD" : "emulator")})");
Console.WriteLine("============================================================");
Console.WriteLine($"  Event Hub            : {Hub}");
Console.WriteLine($"  Target               : {(isCloud ? "CLOUD (West Europe)" : "local emulator")}");
Console.WriteLine($"  Orders (subjects)    : {NUM_ORDERS}");
Console.WriteLine($"  Total events         : {totalEvents}");
Console.WriteLine();

// PRODUCE_ONLY mode: just publish events (used when an external consumer,
// e.g. a deployed Azure Function, is the one parsing them).
if (Environment.GetEnvironmentVariable("PRODUCE_ONLY") == "1")
{
    var swp = Stopwatch.StartNew();
    await using var prod = new EventHubProducerClient(Conn, Hub);
    foreach (var (id, events) in orders)
    {
        using var batch = await prod.CreateBatchAsync(new CreateBatchOptions { PartitionKey = id });
        foreach (var (name, ts) in events)
            batch.TryAdd(new EventData(BinaryData.FromString(
                JsonSerializer.Serialize(new { subjectId = id, eventType = name, timestampMs = ts,
                                               sent = DateTime.UtcNow.Ticks }))));
        await prod.SendAsync(batch);
    }
    Console.WriteLine($"  PRODUCE_ONLY: published {totalEvents} events for {NUM_ORDERS} orders " +
                      $"to '{Hub}' in {swp.Elapsed.TotalMilliseconds:F0} ms");
    return 0;
}

// Producer and consumer run CONCURRENTLY so the measured EnqueuedTime ->
// detection latency is steady-state streaming latency, not backlog drain.
Console.WriteLine("  Streaming (producer || consumer) through Event Hub...");
using var session = new StreamParserSession();
var e2eLatencyMs = new List<double>(NUM_ORDERS);
int consumed = 0, snaps = 0, rejects = 0;
string lastJson = "";
var swRun = Stopwatch.StartNew();

// ── Consumer task: read from earliest, parse, detect, measure latency ──
var consumeTask = Task.Run(async () =>
{
    await using var consumer = new EventHubConsumerClient(
        EventHubConsumerClient.DefaultConsumerGroupName, Conn, Hub);
    using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(90));
    var opts = new ReadEventOptions { MaximumWaitTime = TimeSpan.FromMilliseconds(250) };
    try
    {
        // Fresh cloud hub has no backlog -> read from Earliest (robust, no
        // WAN subscribe race). Emulator persists across runs -> read from
        // Latest so a run sees only its own events.
        await foreach (PartitionEvent pe in consumer.ReadEventsAsync(isCloud, opts, cts.Token))
        {
            if (pe.Data is null) { if (snaps >= NUM_ORDERS) break; else continue; }
            var ev = JsonSerializer.Deserialize<StreamEvent>(pe.Data.EventBody.ToString());
            if (ev is null) continue;
            Interlocked.Increment(ref consumed);

            var rc = session.PushNamed(ev.eventType!, ev.subjectId!, ev.timestampMs);
            if (rc == StreamPushResult.Snapshot)
            {
                // measured on the host clock (sent stamped by producer) to avoid
                // the emulator's EnqueuedTime clock skew.
                e2eLatencyMs.Add((DateTime.UtcNow.Ticks - ev.sent) / (double)TimeSpan.TicksPerMillisecond);
                lastJson = session.GetSnapshotJson() ?? lastJson;
                if (Interlocked.Increment(ref snaps) >= NUM_ORDERS) break;
            }
            else if (rc == StreamPushResult.Reject) Interlocked.Increment(ref rejects);
        }
    }
    catch (OperationCanceledException) { /* idle/timeout */ }
});

// ── Producer: stream events to Event Hub (partitionKey = subjectId) ──
await Task.Delay(2500);   // let the consumer subscribe at Latest before we send
swRun.Restart();          // time only the produce -> detect window (exclude subscribe delay)
await using (var producer = new EventHubProducerClient(Conn, Hub))
{
    foreach (var (id, events) in orders)
    {
        using var batch = await producer.CreateBatchAsync(new CreateBatchOptions { PartitionKey = id });
        foreach (var (name, ts) in events)
            batch.TryAdd(new EventData(BinaryData.FromString(
                JsonSerializer.Serialize(new { subjectId = id, eventType = name, timestampMs = ts,
                                               sent = DateTime.UtcNow.Ticks }))));
        await producer.SendAsync(batch);
    }
}
await consumeTask;
swRun.Stop();

double secs = swRun.Elapsed.TotalSeconds;
Console.WriteLine($"  Streamed {consumed} events, detected {snaps} phrases in {secs * 1000:F1} ms");
Console.WriteLine($"  End-to-end pipeline throughput: {consumed / secs:F0} ev/s");
Console.WriteLine();
Console.WriteLine("  Steady-state ingestion-to-detection latency (send -> snapshot, host clock):");
Report("    e2e", e2eLatencyMs);
Console.WriteLine();
Console.WriteLine($"  Correctness: snapshots {snaps}/{NUM_ORDERS}  rejects={rejects}  " +
                  $"({(snaps == NUM_ORDERS && rejects == 0 ? "OK" : "CHECK")})");
Console.WriteLine($"  Expected outcomes: success={expSuccess} paymentFail={expPayFail} inventoryFail={expInvFail}");
Console.WriteLine($"  Final aggregate JSON: {lastJson}");
Console.WriteLine("============================================================");
return (snaps == NUM_ORDERS && rejects == 0) ? 0 : 1;

// ── helpers ──────────────────────────────────────────────────────────────
static void Report(string label, List<double> xs)
{
    if (xs.Count == 0) { Console.WriteLine($"  {label}: (no samples)"); return; }
    xs.Sort();
    double mean = xs.Average();
    Console.WriteLine($"  {label}: n={xs.Count}  mean={mean:F2}ms  p50={Pct(xs,50):F2}ms  " +
                      $"p99={Pct(xs,99):F2}ms  max={xs[^1]:F2}ms");
}
static double Pct(List<double> sorted, double p)
{
    int idx = (int)Math.Ceiling(p / 100.0 * sorted.Count) - 1;
    return sorted[Math.Clamp(idx, 0, sorted.Count - 1)];
}
static List<(string, long)> BuildSchedule(Outcome o, long start, long durMs)
{
    var ev = new List<(string, long)>();
    long end = start + durMs;
    switch (o)
    {
        case Outcome.Success:
            ev.Add(("ORDER_CREATED", start));
            ev.Add(("PAYMENT_AUTHORIZED", start + durMs / 4));
            ev.Add(("INVENTORY_RESERVED", start + durMs / 2));
            ev.Add(("SHIPMENT_CREATED", start + 3 * durMs / 4));
            ev.Add(("ORDER_COMPLETED", end));
            break;
        case Outcome.PaymentFail:
            ev.Add(("ORDER_CREATED", start));
            ev.Add(("PAYMENT_FAILED", start + durMs / 2));
            ev.Add(("ORDER_CANCELLED", end));
            break;
        case Outcome.InventoryFail:
            ev.Add(("ORDER_CREATED", start));
            ev.Add(("PAYMENT_AUTHORIZED", start + durMs / 3));
            ev.Add(("INVENTORY_UNAVAILABLE", start + 2 * durMs / 3));
            ev.Add(("ORDER_CANCELLED", end));
            break;
    }
    return ev;
}

enum Outcome { Success, PaymentFail, InventoryFail }
sealed record StreamEvent(string? subjectId, string? eventType, long timestampMs, long sent);
sealed class Rng
{
    private ulong _s;
    public Rng(ulong seed) { _s = seed == 0 ? 0x9E3779B97F4A7C15 : seed; }
    public ulong Next() { _s ^= _s << 13; _s ^= _s >> 7; _s ^= _s << 17; return _s; }
    public int NextInt(int bound) => (int)(Next() % (ulong)bound);
}
