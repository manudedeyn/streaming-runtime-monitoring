# Demo Guide: Concurrent Streaming Monitor — Promotor Walkthrough

**Goal:** Show incremental attribute grammar evaluation over an interleaved multi-subject event stream, live on Azure.

**Time needed:** ~5 minutes including explanation.

---

## Prerequisites

Before the meeting:
- Make sure you have the host-level function key (retrieve once with the command below — save it somewhere):
  ```
  az functionapp keys list --name fn-orderparser-mnd --resource-group rg-orderparser --query functionKeys.default -o tsv
  ```
- Make sure PowerShell is open and you are in the repo root:
  ```powershell
  cd C:\Users\manud\Test\incremental-bison-test
  ```

**Infrastructure note:** The Function App runs on an App Service Basic (B1) plan —
a dedicated instance that never scales out.  The BackgroundService and its in-memory
per-subject parser map must stay on a single instance; the Consumption (Dynamic) plan
would split concurrent HTTP bursts across multiple instances, breaking per-subject state.

---

## The Story to Tell (2 minutes, before running anything)

**1. The problem** (point at `grammar/mon.y`):
> "I have an attribute grammar that describes what a valid order lifecycle looks like. Each production rule has semantic actions — the synthesized attributes compute duration, SLA breach status, and outcome. Standard Bison assumes finite input and requires a complete parse tree. I extended it to work on an unbounded stream."

**2. The extension** (point at `SYSTEM_DESIGN.md` § 5 or just explain verbally):
> "The custom Bison build adds speculative cloning: after each token shift, a clone of the parser stack is created, EOF is pushed to it, and if the clone accepts, we know we are at a valid phrase boundary. The callback fires, we read the completed attributes from the live parser after it returns, and those become the observable snapshot. The live parser never sees an EOF — it keeps running."

**3. The scaling problem it solves** (point at `SYSTEM_DESIGN.md` § 13):
> "A single LALR parser can't handle events from multiple subjects interleaved — it expects one consistent token sequence. So I gave each subject its own independent parser state in a hash map. The LALR tables are shared, only the stacks are per-subject. This is what allows genuinely concurrent producers."

---

## Running the Demo (3 minutes)

### Step 1 — Run the concurrent test

```powershell
.\scripts\demo_eventhub.ps1 -Key YOUR_KEY_HERE -OrderCount 6
```

**What it does:**
- Launches 6 PowerShell background jobs simultaneously, each representing an independent order service
- Each job sends its order's events with random 50–200 ms delays between events
- Events from different jobs arrive at the Azure Function App **truly interleaved** over HTTP
- The script then polls the snapshot endpoint until all 6 orders are recognised

**What to point at as it runs:**
- "The 6 jobs are running in parallel right now — ORDER_CREATED for order 1 might arrive after PAYMENT_AUTHORIZED for order 2"
- "The Function App routes each event to its own monpstate* — no interleaving conflicts"

**Expected output:**
```
EH-ORD-001  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)
...
EH-ORD-006  : 5 events sent  (last: ORDER_COMPLETED -> ACCEPTED)

6 / 6 recognised (100%)

completedOrders   expected=6  actual=6  [OK]
slaBreaches       expected=2  actual=2  [OK]
All checks PASSED.
```

### Step 2 — Show the snapshot directly (optional)

```powershell
$key = "YOUR_KEY_HERE"
Invoke-RestMethod "https://fn-orderparser-mnd.azurewebsites.net/api/stream-snapshot?code=$key" | ConvertTo-Json -Depth 5
```

This shows the raw JSON response — point out that `snapshot` is an opaque blob from the DLL; the .NET layer never interprets its fields.

### Step 3 — Show the reset and run again reproducibly (optional)

```powershell
# Reset the session
Invoke-RestMethod -Method POST "https://fn-orderparser-mnd.azurewebsites.net/api/stream-reset?code=$key"

# Run again with a different seed
.\scripts\demo_eventhub.ps1 -Key $key -OrderCount 6 -Seed 99
```

---

## Anticipated Questions

**"Is the .NET layer tied to this specific grammar?"**
> No. The Functions host only knows three things: `SubjectId` (string), `EventType` (string), `TimestampMs` (long). The snapshot JSON is embedded as an opaque blob. To monitor a different domain you swap the DLL — no C# changes.

**"What does incremental mean here — isn't each event just one function call?"**
> The LALR state stack in each `monpstate*` is the incremental state. Each push advances the stack by one step. The stack is never replayed or reset between events — it persists for the lifetime of the BackgroundService. O(1) per event, O(n) total.

**"Why not just use a rules engine / CEP tool?"**
> Attribute grammars give you formal, declarable semantics. The monitoring rules are readable grammar productions with semantic actions, not imperative code. The Bison extension makes this applicable to streaming input, which no existing parser generator supports out of the box.

**"The grammar is synthesized-attribute only — what about inherited attributes?"**
> Synthesized attributes are sufficient for bottom-up KPI aggregation and are a subset of L-attributed. Adding inherited attributes (e.g., passing context downward) is the next extension step and is supported by the L-attributed model described in the proposal.

**"What would break if events arrive out of order within a subject?"**
> The grammar would reject the token sequence for that subject. In practice, Event Hub guarantees per-partition ordering when `partitionKey = subjectId`, which is exactly what `scripts\demo_eventhub.ps1` does.

---

## Bonus: Azure Monitor / Application Insights

After the demo runs, open Application Insights in the Azure portal and show the custom metrics stream.  The BackgroundService emits one metric per recognised phrase:

| Metric name          | What it counts                         |
|----------------------|----------------------------------------|
| PhrasesRecognised    | Total phrases (any outcome)            |
| CompletedOrders      | Orders reaching ORDER_COMPLETED        |
| SlaBreaches          | Orders whose duration exceeded 120 s   |
| CancelledOrders      | Orders reaching ORDER_CANCELLED        |
| PaymentFailures      | Orders with PAYMENT_FAILED             |
| InventoryFailures    | Orders with INVENTORY_UNAVAILABLE      |
| TotalDurationMs      | Cumulative lifecycle duration (ms)     |

**KQL chart query** (paste into Logs → New query):
```kql
customMetrics
| where name in ("CompletedOrders", "SlaBreaches", "CancelledOrders")
| summarize avg(value) by bin(timestamp, 30s), name
| render timechart
```

Run `scripts\demo_eventhub.ps1` multiple times (different `-Seed` values) and watch the metrics climb in near-real-time.

---

## What NOT to Run

- Do not run `scripts\demo_bulk.ps1` during the meeting — it sends 50 sequential orders and takes ~30 seconds with milestone pauses. Save it for showing incremental accumulation in a separate context if asked.
- Do not run `build.bat` — the DLL is already built and deployed.
