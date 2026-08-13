# demo_bulk.ps1 -- Bulk streaming monitor stress test
#
# Generates N orders with a randomised mix of outcome profiles and sends them
# to the Function HTTP endpoint one after the other, showing the aggregate
# KPI attributes accumulate incrementally after every milestone batch.
#
# Note on interleaving
# --------------------
# The current DLL uses a single LALR(1) push parser per stream session.
# Events from different subjects must arrive in complete order-by-order
# sequences; token-level interleaving from simultaneous sources would cause
# parse errors.  True concurrent multi-source support requires per-subject
# parser sessions in the DLL (see SYSTEM_DESIGN.md § 13, Grammar Pluggability).
#
# Order profiles (configurable weights)
#   success-fast : CREATED -> AUTH -> RESERVED -> SHIPMENT -> COMPLETED  (30-90 s)
#   sla-breach   : same flow but 130-300 s (> 120 s SLA threshold)
#   pay-fail     : CREATED -> PAYMENT_FAILED -> CANCELLED
#   inv-fail     : CREATED -> AUTH -> INVENTORY_UNAVAILABLE -> CANCELLED
#
# Usage:
#   .\demo_bulk.ps1                                   # local, 50 orders
#   .\demo_bulk.ps1 -OrderCount 100 -Seed 42          # reproducible run
#   .\demo_bulk.ps1 -Base https://YOUR.azurewebsites.net -Key YOUR_KEY

param(
    [string]$Base        = "http://localhost:7071",
    [string]$Key         = "",
    [int]   $OrderCount  = 50,
    [int]   $Seed        = -1,          # -1 = random; >= 0 for reproducible run
    [int]   $Milestone   = 10,          # print snapshot every N completions
    # Profile weights (must sum to 100)
    [int]   $WtFast      = 50,          # success, no SLA breach
    [int]   $WtSla       = 20,          # success, SLA breach
    [int]   $WtPayFail   = 20,          # payment failure, cancelled
    [int]   $WtInvFail   = 10           # inventory failure, cancelled
)

$AuthSuffix  = if ($Key) { "?code=$Key" } else { "" }
$EventUrl    = "$Base/api/stream-event$AuthSuffix"
$SnapshotUrl = "$Base/api/stream-snapshot$AuthSuffix"
$ResetUrl    = "$Base/api/stream-reset$AuthSuffix"

$rng = if ($Seed -ge 0) { [System.Random]::new($Seed) } else { [System.Random]::new() }

# ---------------------------------------------------------------------------
# Build the per-order event sequences
# ---------------------------------------------------------------------------
# Timestamps are simulated (ms).  Within each order they are strictly
# monotonically increasing so that finalize_order() computes the correct
# duration.  The t0 offset spreads orders across a 0-10 minute window for
# realism; it does not affect correctness (events are sent sequentially).

$plan   = [System.Collections.Generic.List[object]]::new()
$expect = @{ fast=0; sla=0; payFail=0; invFail=0 }

# Build cumulative weight thresholds
$tFast   = $WtFast
$tSla    = $tFast   + $WtSla
$tPayFail= $tSla    + $WtPayFail
# $tInvFail= $tPayFail + $WtInvFail  # = 100

for ($i = 1; $i -le $OrderCount; $i++) {
    $id   = "ORD-{0:D4}" -f $i
    $t0   = 1000 + $rng.Next(0, 600000)   # random start within 10-minute window
    $roll = $rng.Next(100)

    $events = [System.Collections.Generic.List[hashtable]]::new()

    if ($roll -lt $tFast) {
        # Success, fast (30-90 s, within SLA)
        $t1 = $t0 + $rng.Next(1000,   5000)   # PAYMENT_AUTHORIZED
        $t2 = $t1 + $rng.Next(5000,  25000)   # INVENTORY_RESERVED
        $t3 = $t2 + $rng.Next(5000,  25000)   # SHIPMENT_CREATED
        $t4 = $t3 + $rng.Next(5000,  15000)   # ORDER_COMPLETED  (total 30-90 s)
        $events.Add(@{ eventType="ORDER_CREATED";      timestampMs=$t0  })
        $events.Add(@{ eventType="PAYMENT_AUTHORIZED"; timestampMs=$t1  })
        $events.Add(@{ eventType="INVENTORY_RESERVED"; timestampMs=$t2  })
        $events.Add(@{ eventType="SHIPMENT_CREATED";   timestampMs=$t3  })
        $events.Add(@{ eventType="ORDER_COMPLETED";    timestampMs=$t4  })
        $expect.fast++
    }
    elseif ($roll -lt $tSla) {
        # Success, SLA breach (130-300 s)
        $t1 = $t0 + $rng.Next(1000,   5000)
        $t2 = $t1 + $rng.Next(5000,  60000)
        $t3 = $t2 + $rng.Next(5000,  60000)
        $t4 = $t3 + $rng.Next(130000, 300000) # ensures total > 120 s
        $events.Add(@{ eventType="ORDER_CREATED";      timestampMs=$t0  })
        $events.Add(@{ eventType="PAYMENT_AUTHORIZED"; timestampMs=$t1  })
        $events.Add(@{ eventType="INVENTORY_RESERVED"; timestampMs=$t2  })
        $events.Add(@{ eventType="SHIPMENT_CREATED";   timestampMs=$t3  })
        $events.Add(@{ eventType="ORDER_COMPLETED";    timestampMs=$t4  })
        $expect.sla++
    }
    elseif ($roll -lt $tPayFail) {
        # Payment failure
        $t1 = $t0 + $rng.Next(1000,  5000)
        $t2 = $t1 + $rng.Next(1000,  5000)
        $events.Add(@{ eventType="ORDER_CREATED";   timestampMs=$t0  })
        $events.Add(@{ eventType="PAYMENT_FAILED";  timestampMs=$t1  })
        $events.Add(@{ eventType="ORDER_CANCELLED"; timestampMs=$t2  })
        $expect.payFail++
    }
    else {
        # Inventory failure
        $t1 = $t0 + $rng.Next(1000,  5000)
        $t2 = $t1 + $rng.Next(5000, 30000)
        $t3 = $t2 + $rng.Next(1000,  5000)
        $events.Add(@{ eventType="ORDER_CREATED";          timestampMs=$t0  })
        $events.Add(@{ eventType="PAYMENT_AUTHORIZED";     timestampMs=$t1  })
        $events.Add(@{ eventType="INVENTORY_UNAVAILABLE";  timestampMs=$t2  })
        $events.Add(@{ eventType="ORDER_CANCELLED";        timestampMs=$t3  })
        $expect.invFail++
    }

    $plan.Add([PSCustomObject]@{ SubjectId=$id; Events=$events })
}

# ---------------------------------------------------------------------------
# Header
# ---------------------------------------------------------------------------
Write-Host ""
Write-Host "====================================================" -ForegroundColor White
Write-Host "  Bulk Streaming Monitor -- $OrderCount-order stress test" -ForegroundColor White
Write-Host "  Host   : $Base"                                      -ForegroundColor Gray
if ($Seed -ge 0) {
    Write-Host "  Seed   : $Seed  (reproducible run)"              -ForegroundColor Gray
}
Write-Host "====================================================" -ForegroundColor White

# Reset parser to a clean state before this run
Write-Host "  Resetting parser session..." -ForegroundColor Gray
try {
    Invoke-RestMethod -Method POST -Uri $ResetUrl -ContentType "application/json" | Out-Null
    Start-Sleep -Milliseconds 300
} catch {
    Write-Host "  [WARN] Reset failed: $($_.Exception.Message)" -ForegroundColor Yellow
}
Write-Host ""
Write-Host "  Expected breakdown:" -ForegroundColor Cyan
Write-Host "    Success (fast, <= 120 s)  : $($expect.fast)"      -ForegroundColor Green
Write-Host "    Success (SLA breach)      : $($expect.sla)"        -ForegroundColor Red
Write-Host "    Payment failure           : $($expect.payFail)"    -ForegroundColor Yellow
Write-Host "    Inventory failure         : $($expect.invFail)"    -ForegroundColor Yellow
Write-Host "    Total orders              : $OrderCount"
Write-Host ""

# ---------------------------------------------------------------------------
# Helper: poll until completionsRecognised >= target
# ---------------------------------------------------------------------------
function Wait-Completions([int]$target, [int]$timeoutSec = 60) {
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 800
        try {
            $s = Invoke-RestMethod -Method GET -Uri $SnapshotUrl -ErrorAction Stop
            if ($s.completionsRecognised -ge $target) { return $s }
        } catch { }
    }
    Write-Host "  [TIMEOUT] snapshot not ready after ${timeoutSec}s" -ForegroundColor Yellow
    return $null
}

# ---------------------------------------------------------------------------
# Helper: print the current aggregate snapshot
# ---------------------------------------------------------------------------
function Show-Snapshot([object]$snap, [string]$label) {
    if (-not $snap) { return }
    $s = $snap.snapshot
    $breachPct = if ($s.totalPhrases -gt 0) {
        [math]::Round(100.0 * $s.slaBreaches / $s.totalPhrases, 1)
    } else { 0 }

    Write-Host ""
    Write-Host ("  +-- {0} ({1} phrase(s) recognised) " -f $label, $snap.completionsRecognised) -ForegroundColor Cyan
    Write-Host "  |  totalPhrases       : $($s.totalPhrases)"
    Write-Host "  |  completedOrders    : $($s.completedOrders)"
    Write-Host "  |  cancelledOrders    : $($s.cancelledOrders)"
    Write-Host "  |    paymentFailures  : $($s.paymentFailures)"
    Write-Host "  |    inventoryFailures: $($s.inventoryFailures)"
    if ($s.slaBreaches -gt 0) {
        Write-Host ("  |  slaBreaches        : {0}  ({1}% of all orders)  *** SLA VIOLATIONS ***" -f $s.slaBreaches, $breachPct) -ForegroundColor Red
    } else {
        Write-Host "  |  slaBreaches        : 0"
    }
    Write-Host "  |  totalDurationMs    : $($s.totalDurationMs) ms"

    $dur = [math]::Round($s.lastDurationSeconds, 1)
    if ($s.lastSlaBreached -eq $true) {
        Write-Host ("  |  last: {0,-16} {1,-12} {2} s  *** BREACH ***" -f $s.lastSubjectId, $s.lastStatus, $dur) -ForegroundColor Red
    } else {
        Write-Host ("  |  last: {0,-16} {1,-12} {2} s" -f $s.lastSubjectId, $s.lastStatus, $dur)
    }
    Write-Host "  +------------------------------------------------------------" -ForegroundColor Cyan
    Write-Host ""
}

# ---------------------------------------------------------------------------
# Send all orders
# ---------------------------------------------------------------------------
Write-Host "  Sending orders..." -ForegroundColor Cyan
Write-Host ""

$sentOrders = 0
$errors     = 0
$nextMilestone = $Milestone

foreach ($order in $plan) {
    foreach ($ev in $order.Events) {
        $body = @{
            subjectId   = $order.SubjectId
            eventType   = $ev['eventType']
            timestampMs = $ev['timestampMs']
        } | ConvertTo-Json

        try {
            Invoke-RestMethod -Method POST -Uri $EventUrl -Body $body `
                -ContentType "application/json" | Out-Null
        } catch {
            $errors++
            Write-Host ("  [WARN] {0} {1}: {2}" -f $order.SubjectId, $ev['eventType'], $_.Exception.Message) -ForegroundColor Red
        }
    }

    $sentOrders++

    # Milestone snapshot
    if ($sentOrders -eq $nextMilestone -or $sentOrders -eq $OrderCount) {
        $label = if ($sentOrders -eq $OrderCount) { "FINAL" } else { "After $sentOrders orders" }
        Write-Host ("  [ {0,3} / {1} sent ]  Waiting for completion..." -f $sentOrders, $OrderCount) -ForegroundColor Gray
        $snap = Wait-Completions $sentOrders
        Show-Snapshot $snap $label
        $nextMilestone += $Milestone
    }
}

# ---------------------------------------------------------------------------
# Validation: expected vs actual
# ---------------------------------------------------------------------------
# $snap already holds the final snapshot returned by the last Wait-Completions call.
$s = $snap.snapshot

$expCompleted = $expect.fast + $expect.sla
$expCancelled = $expect.payFail + $expect.invFail

Write-Host "  Validation (expected vs actual):" -ForegroundColor Cyan
Write-Host ("    {0,-24} expected={1,3}  actual={2,3}  {3}" -f "completedOrders",  $expCompleted,        $s.completedOrders,  $(if ($s.completedOrders   -eq $expCompleted)       { "[OK]" } else { "[MISMATCH]" }))
Write-Host ("    {0,-24} expected={1,3}  actual={2,3}  {3}" -f "cancelledOrders",  $expCancelled,        $s.cancelledOrders,  $(if ($s.cancelledOrders   -eq $expCancelled)       { "[OK]" } else { "[MISMATCH]" }))
Write-Host ("    {0,-24} expected={1,3}  actual={2,3}  {3}" -f "paymentFailures",  $expect.payFail,      $s.paymentFailures,  $(if ($s.paymentFailures   -eq $expect.payFail)     { "[OK]" } else { "[MISMATCH]" }))
Write-Host ("    {0,-24} expected={1,3}  actual={2,3}  {3}" -f "inventoryFailures",$expect.invFail,      $s.inventoryFailures,$(if ($s.inventoryFailures -eq $expect.invFail)     { "[OK]" } else { "[MISMATCH]" }))
Write-Host ("    {0,-24} expected={1,3}  actual={2,3}  {3}" -f "slaBreaches",      $expect.sla,          $s.slaBreaches,      $(if ($s.slaBreaches       -eq $expect.sla)         { "[OK]" } else { "[MISMATCH]" }))
Write-Host ""

if ($errors -gt 0) {
    Write-Host "  HTTP errors: $errors" -ForegroundColor Red
}
Write-Host "  Done. Snapshot endpoint: $SnapshotUrl" -ForegroundColor White
Write-Host ""
