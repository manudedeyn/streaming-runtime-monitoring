# demo_eventhub.ps1 -- Live Event Hub integration test
#
# Simulates N independent "order services" each sending their own event
# sequence to the Azure Event Hub.  Sources are truly concurrent: PowerShell
# background jobs run in parallel.  The Event Hub partitions by subjectId,
# so each subject's events arrive in order on their partition.  The
# StreamWorkerService processes partition batches sequentially, keeping the
# single LALR parser state consistent.
#
# Ordering contract:
#   Per-subject event ordering is guaranteed by setting partitionKey = subjectId.
#   Events from DIFFERENT subjects therefore arrive as separate batches and
#   are consumed in partition order — the grammar sees complete orders one
#   at a time, while at the network level producers are genuinely concurrent.
#
# Usage:
#   .\demo_eventhub.ps1 -Key YOUR_FUNCTION_KEY
#   .\demo_eventhub.ps1 -Key YOUR_FUNCTION_KEY -OrderCount 10

param(
    [string]$Base        = "https://fn-orderparser-mnd.azurewebsites.net",
    [string]$Key         = "",
    [int]   $OrderCount  = 6,
    [int]   $Seed        = 42
)

if (-not $Key) {
    Write-Host "Usage: .\demo_eventhub.ps1 -Key YOUR_FUNCTION_KEY" -ForegroundColor Red
    exit 1
}

$AuthSuffix  = "?code=$Key"
$EventUrl    = "$Base/api/stream-event$AuthSuffix"
$SnapshotUrl = "$Base/api/stream-snapshot$AuthSuffix"
$ResetUrl    = "$Base/api/stream-reset$AuthSuffix"

$rng = [System.Random]::new($Seed)

# ---------------------------------------------------------------------------
# Generate order plans
# ---------------------------------------------------------------------------
$orders = [System.Collections.Generic.List[PSCustomObject]]::new()
$expect = @{ completed=0; cancelled=0; payFail=0; invFail=0; sla=0 }

for ($i = 1; $i -le $OrderCount; $i++) {
    $id   = "EH-ORD-{0:D3}" -f $i
    $t0   = 1000 + ($i * 5000)   # stagger start times
    $roll = $rng.Next(100)

    $events = @()

    if ($roll -lt 50) {
        # Success, fast (30-90 s)
        $t1 = $t0 + 2000; $t2 = $t1 + 10000; $t3 = $t2 + 15000; $t4 = $t3 + 18000
        $events = @(
            @{eventType="ORDER_CREATED";      timestampMs=$t0},
            @{eventType="PAYMENT_AUTHORIZED"; timestampMs=$t1},
            @{eventType="INVENTORY_RESERVED"; timestampMs=$t2},
            @{eventType="SHIPMENT_CREATED";   timestampMs=$t3},
            @{eventType="ORDER_COMPLETED";    timestampMs=$t4}
        )
        $expect.completed++
    }
    elseif ($roll -lt 70) {
        # Success, SLA breach (> 120 s)
        $t1 = $t0 + 2000; $t2 = $t1 + 30000; $t3 = $t2 + 60000; $t4 = $t3 + 40000
        $events = @(
            @{eventType="ORDER_CREATED";      timestampMs=$t0},
            @{eventType="PAYMENT_AUTHORIZED"; timestampMs=$t1},
            @{eventType="INVENTORY_RESERVED"; timestampMs=$t2},
            @{eventType="SHIPMENT_CREATED";   timestampMs=$t3},
            @{eventType="ORDER_COMPLETED";    timestampMs=$t4}
        )
        $expect.completed++
        $expect.sla++
    }
    elseif ($roll -lt 88) {
        # Payment failure
        $events = @(
            @{eventType="ORDER_CREATED";   timestampMs=$t0},
            @{eventType="PAYMENT_FAILED";  timestampMs=($t0+2000)},
            @{eventType="ORDER_CANCELLED"; timestampMs=($t0+4000)}
        )
        $expect.cancelled++
        $expect.payFail++
    }
    else {
        # Inventory failure
        $events = @(
            @{eventType="ORDER_CREATED";         timestampMs=$t0},
            @{eventType="PAYMENT_AUTHORIZED";    timestampMs=($t0+2000)},
            @{eventType="INVENTORY_UNAVAILABLE"; timestampMs=($t0+10000)},
            @{eventType="ORDER_CANCELLED";       timestampMs=($t0+12000)}
        )
        $expect.cancelled++
        $expect.invFail++
    }

    $orders.Add([PSCustomObject]@{ SubjectId=$id; Events=$events })
}

# ---------------------------------------------------------------------------
# Header
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "========================================================" -ForegroundColor White
Write-Host "  Event Hub Live Test -- $OrderCount concurrent order sources" -ForegroundColor White
Write-Host "  Host  : $Base"                                             -ForegroundColor Gray
Write-Host "  Seed  : $Seed  (reproducible)"                            -ForegroundColor Gray
Write-Host "========================================================" -ForegroundColor White
Write-Host ""
Write-Host "  Expected:"                                 -ForegroundColor Cyan
Write-Host "    completedOrders   : $($expect.completed)"
Write-Host "    cancelledOrders   : $($expect.cancelled)"
Write-Host "    paymentFailures   : $($expect.payFail)"
Write-Host "    inventoryFailures : $($expect.invFail)"
Write-Host "    slaBreaches       : $($expect.sla)"
Write-Host ""

# Reset parser
Write-Host "  Resetting parser session..." -ForegroundColor Gray
try {
    Invoke-RestMethod -Method POST -Uri $ResetUrl -ContentType "application/json" | Out-Null
    Start-Sleep -Milliseconds 500
} catch {
    Write-Host "  [ERROR] Reset failed: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}

# ---------------------------------------------------------------------------
# Send orders concurrently using background jobs
# Each job = one independent "order service" sending its own event sequence.
# Jobs run in parallel — events from different subjects arrive at the server
# concurrently, demonstrating genuine multi-source ingestion.
# ---------------------------------------------------------------------------
Write-Host "  Launching $OrderCount concurrent producer jobs..." -ForegroundColor Cyan
Write-Host ""

$jobs = foreach ($order in $orders) {
    $subjectId = $order.SubjectId
    $events    = $order.Events
    $url       = $EventUrl

    Start-Job -ScriptBlock {
        param($subjectId, $events, $url)

        $results = @()
        foreach ($ev in $events) {
            $body = @{
                subjectId   = $subjectId
                eventType   = $ev.eventType
                timestampMs = $ev.timestampMs
            } | ConvertTo-Json

            try {
                $r = Invoke-RestMethod -Method POST -Uri $url -Body $body `
                    -ContentType "application/json" -ErrorAction Stop
                $results += "$($ev.eventType) -> $($r.status)"
            } catch {
                $results += "$($ev.eventType) -> ERROR: $($_.Exception.Message)"
            }

            # Small random delay between events within the same order
            # (simulates realistic event spacing from a real microservice)
            Start-Sleep -Milliseconds (Get-Random -Minimum 50 -Maximum 200)
        }

        return [PSCustomObject]@{
            SubjectId = $subjectId
            Results   = $results
        }
    } -ArgumentList $subjectId, $events, $url
}

Write-Host "  Waiting for all $OrderCount producers to finish..." -ForegroundColor Gray
$results = $jobs | Wait-Job | Receive-Job
$jobs | Remove-Job

Write-Host ""
Write-Host "  Producer results:" -ForegroundColor Cyan
foreach ($r in $results | Sort-Object SubjectId) {
    $lastResult = $r.Results[-1]
    $ok = $lastResult -match "ACCEPTED"
    $color = if ($ok) { "Green" } else { "Red" }
    Write-Host ("    {0,-14} : {1} events sent  (last: {2})" -f `
        $r.SubjectId, $r.Results.Count, $lastResult) -ForegroundColor $color
}

# ---------------------------------------------------------------------------
# Wait for all completions and show final snapshot
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "  Waiting for all $OrderCount phrases to be recognised..." -ForegroundColor Gray
$deadline = (Get-Date).AddSeconds(90)
$snap = $null

while ((Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 1000
    try {
        $snap = Invoke-RestMethod -Method GET -Uri $SnapshotUrl -ErrorAction Stop
        $pct  = [math]::Round(100 * $snap.completionsRecognised / $OrderCount)
        Write-Host ("    {0,2} / {1} recognised ({2}%)" -f `
            $snap.completionsRecognised, $OrderCount, $pct) -ForegroundColor Gray
        if ($snap.completionsRecognised -ge $OrderCount) { break }
    } catch { }
}

if ($null -eq $snap -or $snap.completionsRecognised -lt $OrderCount) {
    Write-Host ""
    Write-Host ("  [PARTIAL] Only {0}/{1} recognised -- grammar ordering constraint may have been" -f `
        $snap.completionsRecognised, $OrderCount) -ForegroundColor Yellow
    Write-Host "  violated by concurrent event interleaving. See SYSTEM_DESIGN.md for ordering notes." -ForegroundColor Yellow
}

# Final snapshot
$s = $snap.snapshot
$breachPct = if ($s.totalPhrases -gt 0) {
    [math]::Round(100.0 * $s.slaBreaches / $s.totalPhrases, 1) } else { 0 }

Write-Host ""
$snapHeader = "  +-- Final snapshot (" + $snap.completionsRecognised + " / " + $OrderCount + " phrases) -----------"
Write-Host $snapHeader -ForegroundColor Cyan
Write-Host "  |  totalPhrases       : $($s.totalPhrases)"
Write-Host "  |  completedOrders    : $($s.completedOrders)"
Write-Host "  |  cancelledOrders    : $($s.cancelledOrders)"
Write-Host "  |    paymentFailures  : $($s.paymentFailures)"
Write-Host "  |    inventoryFailures: $($s.inventoryFailures)"
if ($s.slaBreaches -gt 0) {
    Write-Host ("  |  slaBreaches        : " + $s.slaBreaches + "  (" + $breachPct + "pct of orders)  *** SLA VIOLATIONS ***") -ForegroundColor Red
} else {
    Write-Host "  |  slaBreaches        : 0"
}
Write-Host "  |  totalDurationMs    : $($s.totalDurationMs) ms"
Write-Host "  +--------------------------------------------------------------" -ForegroundColor Cyan
Write-Host ""

# Validation
Write-Host "  Validation (expected vs actual):" -ForegroundColor Cyan
$checks = @(
    @{Label="completedOrders";   Expected=$expect.completed; Actual=$s.completedOrders},
    @{Label="cancelledOrders";   Expected=$expect.cancelled; Actual=$s.cancelledOrders},
    @{Label="paymentFailures";   Expected=$expect.payFail;   Actual=$s.paymentFailures},
    @{Label="inventoryFailures"; Expected=$expect.invFail;   Actual=$s.inventoryFailures},
    @{Label="slaBreaches";       Expected=$expect.sla;       Actual=$s.slaBreaches}
)
$allOk = $true
foreach ($c in $checks) {
    $ok    = $c.Actual -eq $c.Expected
    $tag   = if ($ok) { "[OK]" } else { "[MISMATCH]" }
    $color = if ($ok) { "Green" } else { "Red" }
    if (-not $ok) { $allOk = $false }
    Write-Host ("    {0,-22} expected={1,3}  actual={2,3}  {3}" -f `
        $c.Label, $c.Expected, $c.Actual, $tag) -ForegroundColor $color
}

Write-Host ""
if ($allOk -and $snap.completionsRecognised -eq $OrderCount) {
    Write-Host "  All checks PASSED." -ForegroundColor Green
} else {
    Write-Host "  Some checks FAILED -- concurrent interleaving violated grammar ordering." -ForegroundColor Yellow
    Write-Host "  Per-subject parser sessions (see SYSTEM_DESIGN.md) would fix this." -ForegroundColor Yellow
}
Write-Host ""
