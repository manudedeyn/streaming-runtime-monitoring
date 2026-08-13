# demo.ps1 -- End-to-end streaming monitor demo
#
# Sends three orders through the Function HTTP endpoint and shows the
# accumulating attributes after each one completes.
#
# Order story:
#   ORD-FAST-001  Success, 45 s        -- no SLA breach
#   ORD-FAIL-001  Payment failure      -- cancelled
#   ORD-SLA-001   Success, 220 s       -- SLA BREACH (threshold: 120 s)
#
# Usage:
#   .\demo.ps1                                    # local: http://localhost:7071
#   .\demo.ps1 -Base https://YOUR.azurewebsites.net -Key YOUR_FUNCTION_KEY

param(
    [string]$Base = "http://localhost:7071",
    [string]$Key  = ""
)

$AuthSuffix  = if ($Key) { "?code=$Key" } else { "" }
$EventUrl    = "$Base/api/stream-event$AuthSuffix"
$SnapshotUrl = "$Base/api/stream-snapshot$AuthSuffix"
$ResetUrl    = "$Base/api/stream-reset$AuthSuffix"

function Send-Event($subjectId, $eventType, $timestampMs) {
    $body = @{ subjectId = $subjectId; eventType = $eventType; timestampMs = $timestampMs } | ConvertTo-Json
    try {
        Invoke-RestMethod -Method POST -Uri $EventUrl -Body $body -ContentType "application/json" | Out-Null
    } catch {
        Write-Host "  [ERROR] $eventType -> $($_.Exception.Message)" -ForegroundColor Red
    }
}

function Reset-Stream {
    try {
        Invoke-RestMethod -Method POST -Uri $ResetUrl -ContentType "application/json" | Out-Null
        Start-Sleep -Milliseconds 300   # let the worker process the reset sentinel
    } catch {
        Write-Host "  [WARN] Reset failed: $($_.Exception.Message)" -ForegroundColor Yellow
    }
}

function Wait-ForSnapshot($expectedCompletions, [int]$timeoutSec = 20) {
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 800
        try {
            $snap = Invoke-RestMethod -Method GET -Uri $SnapshotUrl -ErrorAction Stop
            if ($snap.completionsRecognised -ge $expectedCompletions) { return $snap }
        } catch { }
    }
    Write-Host "  [TIMEOUT] snapshot not ready after ${timeoutSec}s" -ForegroundColor Yellow
    return $null
}

function Show-Snapshot($snap) {
    if (-not $snap) { return }
    $s = $snap.snapshot
    Write-Host ""
    Write-Host "  +-- Aggregate attributes ($($snap.completionsRecognised) phrase(s) recognised) ------" -ForegroundColor Cyan
    Write-Host "  |  totalPhrases       : $($s.totalPhrases)"
    Write-Host "  |  completedOrders    : $($s.completedOrders)"
    Write-Host "  |  cancelledOrders    : $($s.cancelledOrders)"
    Write-Host "  |  paymentFailures    : $($s.paymentFailures)"
    Write-Host "  |  inventoryFailures  : $($s.inventoryFailures)"
    if ($s.slaBreaches -gt 0) {
        Write-Host "  |  slaBreaches        : $($s.slaBreaches)  *** SLA VIOLATIONS ***" -ForegroundColor Red
    } else {
        Write-Host "  |  slaBreaches        : $($s.slaBreaches)"
    }
    Write-Host "  |  totalDurationMs    : $($s.totalDurationMs) ms"
    Write-Host "  |  lastSubjectId      : $($s.lastSubjectId)"
    Write-Host "  |  lastStatus         : $($s.lastStatus)"
    $dur = [math]::Round($s.lastDurationSeconds, 1)
    if ($s.lastSlaBreached -eq $true) {
        Write-Host "  |  lastDuration       : ${dur} s  *** BREACH (> 120 s) ***" -ForegroundColor Red
    } else {
        Write-Host "  |  lastDuration       : ${dur} s  (within SLA)"
    }
    Write-Host "  +-------------------------------------------------------------------" -ForegroundColor Cyan
    Write-Host ""
}

# ---------------------------------------------------------------------------

Write-Host ""
Write-Host "====================================================" -ForegroundColor White
Write-Host "  Streaming Monitor -- incremental attribute demo"    -ForegroundColor White
Write-Host "  Host: $Base"                                        -ForegroundColor Gray
Write-Host "====================================================" -ForegroundColor White
Write-Host ""

# Reset parser to a clean state before this run
Write-Host "  Resetting parser session..." -ForegroundColor Gray
Reset-Stream

# Order 1: Normal success, 45 seconds (start at t=1000 to avoid ts=0 sentinel)
Write-Host "[ Order 1 ]  ORD-FAST-001 -- Success, 45 s (no SLA breach)" -ForegroundColor Green
Send-Event "ORD-FAST-001" "ORDER_CREATED"       1000
Send-Event "ORD-FAST-001" "PAYMENT_AUTHORIZED"  6000
Send-Event "ORD-FAST-001" "INVENTORY_RESERVED"  16000
Send-Event "ORD-FAST-001" "SHIPMENT_CREATED"    31000
Send-Event "ORD-FAST-001" "ORDER_COMPLETED"     46000
Write-Host "  Waiting for parser to recognise completion..."
$snap = Wait-ForSnapshot 1
Show-Snapshot $snap

# Order 2: Payment failure, cancelled quickly
Write-Host "[ Order 2 ]  ORD-FAIL-001 -- Payment failure, cancelled" -ForegroundColor Yellow
Send-Event "ORD-FAIL-001" "ORDER_CREATED"    61000
Send-Event "ORD-FAIL-001" "PAYMENT_FAILED"   64000
Send-Event "ORD-FAIL-001" "ORDER_CANCELLED"  64500
Write-Host "  Waiting for parser to recognise completion..."
$snap = Wait-ForSnapshot 2
Show-Snapshot $snap

# Order 3: SLA breach -- slow fulfilment, 220 seconds total
Write-Host "[ Order 3 ]  ORD-SLA-001 -- Success but SLA BREACH (220 s > 120 s threshold)" -ForegroundColor Red
Send-Event "ORD-SLA-001" "ORDER_CREATED"       91000
Send-Event "ORD-SLA-001" "PAYMENT_AUTHORIZED"  96000
Send-Event "ORD-SLA-001" "INVENTORY_RESERVED"  151000
Send-Event "ORD-SLA-001" "SHIPMENT_CREATED"    231000
Send-Event "ORD-SLA-001" "ORDER_COMPLETED"     311000
Write-Host "  Waiting for parser to recognise completion..."
$snap = Wait-ForSnapshot 3
Show-Snapshot $snap

Write-Host "Demo complete." -ForegroundColor White
Write-Host "Snapshot endpoint: $SnapshotUrl" -ForegroundColor Gray
