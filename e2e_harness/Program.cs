using System.Diagnostics;
using StreamMonitor;

// ─────────────────────────────────────────────────────────────────────────
// In-process end-to-end monitoring harness.
//
// Drives the streaming runtime through the EXACT production P/Invoke ABI
// (StreamParserSession -> stream_monitor native lib) that the Azure Functions
// host uses, over a realistic interleaved multi-subject order-lifecycle
// stream. Measures the managed -> native -> JSON path: throughput, per-event
// push latency distribution, and the snapshot round-trip. This is the cloud
// pipeline minus the Event Hub network hop (measured separately).
// ─────────────────────────────────────────────────────────────────────────

const int  WAVES            = 500;   // sessions (bounded-concurrency recycling)
const int  SUBJECTS_PER_WAVE = 100;  // concurrent subjects per session (< 256 map cap)
const long SLA_MS           = 120_000;

// Deterministic PRNG (no Random() seed dependence on wall clock -> reproducible).
var rng = new Rng(0xC0FFEE);

double tickToUs = 1_000_000.0 / Stopwatch.Frequency;

var pushLatencyUs = new List<double>(WAVES * SUBJECTS_PER_WAVE * 5);
var snapLatencyUs = new List<double>(WAVES * SUBJECTS_PER_WAVE);

long totalEvents = 0, totalSnaps = 0, totalRejects = 0;
int expSuccess = 0, expPayFail = 0, expInvFail = 0, expSlaBreach = 0;
string lastSnapshotJson = "";

var swAll = Stopwatch.StartNew();

for (int w = 0; w < WAVES; w++)
{
    using var session = new StreamParserSession();

    // Build SUBJECTS_PER_WAVE orders with assigned outcomes + event schedules.
    var orders = new List<Order>(SUBJECTS_PER_WAVE);
    for (int s = 0; s < SUBJECTS_PER_WAVE; s++)
    {
        string id = $"ORD-{w:D4}-{s:D3}";
        int roll = rng.NextInt(100);
        Outcome outcome = roll < 80 ? Outcome.Success
                        : roll < 92 ? Outcome.PaymentFail
                                    : Outcome.InventoryFail;

        long start = (long)w * 1_000_000L + s * 1000L;
        // duration 5s..300s so a realistic minority breach the 120s SLA
        long durationMs = 5_000 + rng.NextInt(295_000);
        var (events, breach) = BuildSchedule(outcome, start, durationMs, SLA_MS);

        orders.Add(new Order(id, events));
        switch (outcome)
        {
            case Outcome.Success:       expSuccess++;  if (breach) expSlaBreach++; break;
            case Outcome.PaymentFail:   expPayFail++;  break;
            case Outcome.InventoryFail: expInvFail++;  break;
        }
    }

    // Interleave: round-robin one pending event per active order each tick.
    // This mimics an Event Hub partition feed of concurrent subjects.
    int maxLen = 0; foreach (var o in orders) maxLen = Math.Max(maxLen, o.Events.Count);
    for (int tick = 0; tick < maxLen; tick++)
    {
        foreach (var o in orders)
        {
            if (tick >= o.Events.Count) continue;
            var (name, ts) = o.Events[tick];

            long t0 = Stopwatch.GetTimestamp();
            var rc = session.PushNamed(name, o.Id, ts);
            long t1 = Stopwatch.GetTimestamp();
            pushLatencyUs.Add((t1 - t0) * tickToUs);
            totalEvents++;

            if (rc == StreamPushResult.Snapshot)
            {
                long s0 = Stopwatch.GetTimestamp();
                var json = session.GetSnapshotJson();
                long s1 = Stopwatch.GetTimestamp();
                snapLatencyUs.Add((s1 - s0) * tickToUs);
                totalSnaps++;
                if (json is not null) lastSnapshotJson = json;
            }
            else if (rc == StreamPushResult.Reject)
            {
                totalRejects++;
            }
        }
    }
}

swAll.Stop();

double elapsedMs = swAll.Elapsed.TotalMilliseconds;
int totalOrders = WAVES * SUBJECTS_PER_WAVE;

Console.WriteLine("============================================================");
Console.WriteLine("  End-to-end monitoring harness (managed -> native -> JSON) ");
Console.WriteLine("  Path: .NET StreamParserSession P/Invoke -> stream_monitor ");
Console.WriteLine("        (the exact ABI the Azure Functions host calls)      ");
Console.WriteLine("============================================================");
Console.WriteLine($"  Grammar              : order lifecycle (mon)");
Console.WriteLine($"  Sessions (waves)     : {WAVES}");
Console.WriteLine($"  Subjects per wave    : {SUBJECTS_PER_WAVE}");
Console.WriteLine($"  Total orders         : {totalOrders}");
Console.WriteLine($"  Total events pushed  : {totalEvents}");
Console.WriteLine();
Console.WriteLine($"  Wall-clock elapsed   : {elapsedMs,10:F2} ms");
Console.WriteLine($"  Throughput           : {totalEvents / elapsedMs * 1000.0,10:F0} events/sec");
Console.WriteLine($"  Order completion rate: {totalOrders / elapsedMs * 1000.0,10:F0} orders/sec");
Console.WriteLine();
Console.WriteLine("  Per-event push latency (managed->native round trip):");
Report("    push", pushLatencyUs);
Console.WriteLine("  Snapshot retrieval latency (native JSON -> managed):");
Report("    snap", snapLatencyUs);
Console.WriteLine();
Console.WriteLine("  Correctness:");
Console.WriteLine($"    snapshots detected : {totalSnaps} / {totalOrders} expected   ({(totalSnaps == totalOrders ? "OK" : "MISMATCH")})");
Console.WriteLine($"    rejects            : {totalRejects} (expected 0 on happy/failure flows)");
Console.WriteLine($"    expected outcomes  : success={expSuccess} paymentFail={expPayFail} inventoryFail={expInvFail} slaBreaches~={expSlaBreach}");
Console.WriteLine();
Console.WriteLine("  Sample aggregate snapshot JSON (final session):");
Console.WriteLine("    " + lastSnapshotJson);
Console.WriteLine("============================================================");

return (totalSnaps == totalOrders && totalRejects == 0) ? 0 : 1;

// ── helpers ──────────────────────────────────────────────────────────────
static void Report(string label, List<double> xs)
{
    if (xs.Count == 0) { Console.WriteLine($"  {label}: (no samples)"); return; }
    xs.Sort();
    double mean = 0; foreach (var v in xs) mean += v; mean /= xs.Count;
    Console.WriteLine($"  {label}: n={xs.Count}  mean={mean:F3}us  p50={Pct(xs,50):F3}us  " +
                      $"p99={Pct(xs,99):F3}us  p99.9={Pct(xs,99.9):F3}us  max={xs[^1]:F3}us");
}
static double Pct(List<double> sorted, double p)
{
    int idx = (int)Math.Ceiling(p / 100.0 * sorted.Count) - 1;
    return sorted[Math.Clamp(idx, 0, sorted.Count - 1)];
}

static (List<(string, long)>, bool) BuildSchedule(Outcome o, long start, long durMs, long slaMs)
{
    var ev = new List<(string, long)>();
    long end = start + durMs;
    switch (o)
    {
        case Outcome.Success:
            ev.Add(("ORDER_CREATED",      start));
            ev.Add(("PAYMENT_AUTHORIZED", start + durMs / 4));
            ev.Add(("INVENTORY_RESERVED", start + durMs / 2));
            ev.Add(("SHIPMENT_CREATED",   start + 3 * durMs / 4));
            ev.Add(("ORDER_COMPLETED",    end));
            break;
        case Outcome.PaymentFail:
            ev.Add(("ORDER_CREATED",  start));
            ev.Add(("PAYMENT_FAILED", start + durMs / 2));
            ev.Add(("ORDER_CANCELLED", end));
            break;
        case Outcome.InventoryFail:
            ev.Add(("ORDER_CREATED",         start));
            ev.Add(("PAYMENT_AUTHORIZED",    start + durMs / 3));
            ev.Add(("INVENTORY_UNAVAILABLE", start + 2 * durMs / 3));
            ev.Add(("ORDER_CANCELLED",       end));
            break;
    }
    bool breach = o == Outcome.Success && durMs > slaMs;
    return (ev, breach);
}

enum Outcome { Success, PaymentFail, InventoryFail }
record struct Order(string Id, List<(string Name, long Ts)> Events);

// small deterministic xorshift PRNG
sealed class Rng
{
    private ulong _s;
    public Rng(ulong seed) { _s = seed == 0 ? 0x9E3779B97F4A7C15 : seed; }
    public ulong Next() { _s ^= _s << 13; _s ^= _s >> 7; _s ^= _s << 17; return _s; }
    public int NextInt(int boundExclusive) => (int)(Next() % (ulong)boundExclusive);
}
