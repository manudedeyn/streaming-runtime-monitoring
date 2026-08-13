#Requires -Version 5.1
<#
.SYNOPSIS
    Run all three grammar benchmarks and print a comparison table.

.DESCRIPTION
    Executes bench_order.exe, bench_tx.exe, and bench_pipeline.exe in sequence,
    captures their BENCH_SUMMARY output lines, and formats a side-by-side
    comparison table suitable for a thesis appendix.

.NOTES
    Run build.bat first to compile the benchmark executables.
    All numbers are averages over the measured waves; see bench.c for methodology.
#>

param(
    [string]$BuildDir = "build"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# ── Locate executables ──────────────────────────────────────────────────────
$exes = @(
    [pscustomobject]@{ Name = "order";    Exe = "$BuildDir\bench_order.exe"    }
    [pscustomobject]@{ Name = "tx";       Exe = "$BuildDir\bench_tx.exe"       }
    [pscustomobject]@{ Name = "pipeline"; Exe = "$BuildDir\bench_pipeline.exe" }
)

foreach ($e in $exes) {
    if (-not (Test-Path $e.Exe)) {
        Write-Error "Missing: $($e.Exe)`nRun build.bat first."
    }
}

# ── Run benchmarks and collect results ─────────────────────────────────────
$results = @()

foreach ($e in $exes) {
    Write-Host ""
    Write-Host "Running $($e.Exe) ..." -ForegroundColor Cyan

    $output = & $e.Exe 2>&1
    $output | Write-Host

    # Parse the machine-readable BENCH_SUMMARY line
    $summaryLine = $output | Where-Object { $_ -match "^BENCH_SUMMARY " } | Select-Object -Last 1
    if (-not $summaryLine) {
        Write-Warning "No BENCH_SUMMARY line from $($e.Exe); skipping."
        continue
    }

    # Extract key=value pairs
    $kvs = @{}
    foreach ($part in ($summaryLine -replace "^BENCH_SUMMARY\s+","" -split "\s+")) {
        $kv = $part -split "=", 2
        if ($kv.Count -eq 2) { $kvs[$kv[0]] = $kv[1] }
    }

    $results += [pscustomobject]@{
        Grammar          = $kvs["grammar"]
        EventsPerPhrase  = [int]$kvs["events_per_phrase"]
        ThroughputKEps   = [math]::Round([double]$kvs["throughput"] / 1000, 1)
        SnapshotRateKSps = [math]::Round([double]$kvs["snapshot_rate"] / 1000, 1)
        AvgPushUs        = [math]::Round([double]$kvs["avg_push_us"], 3)
        SnapshotPushUs   = [math]::Round([double]$kvs["snapshot_push_us"], 3)
        OverheadRatio    = [math]::Round([double]$kvs["overhead_ratio"], 2)
    }
}

if ($results.Count -eq 0) {
    Write-Error "No benchmark results collected."
}

# ── Print comparison table ──────────────────────────────────────────────────
$div = "=" * 88

Write-Host ""
Write-Host $div
Write-Host "  STREAMING MONITOR  --  MULTI-GRAMMAR BENCHMARK COMPARISON"
Write-Host $div
Write-Host ("  " + "Grammar".PadRight(10) + "  " + "Ev/phr".PadLeft(7) + "  " + `
    "Throughput".PadLeft(14) + "  " + "Snapshots/s".PadLeft(14) + "  " + `
    "Avg push".PadLeft(13) + "  " + "Snap push".PadLeft(13) + "  " + "Overhead".PadLeft(9))
Write-Host ("  " + "".PadRight(10) + "  " + "".PadLeft(7) + "  " + `
    "K events/s".PadLeft(14) + "  " + "K phrases/s".PadLeft(14) + "  " + `
    "us/push".PadLeft(13) + "  " + "us/push".PadLeft(13) + "  " + "ratio".PadLeft(9))
Write-Host ("-" * 88)

foreach ($r in $results) {
    $thr   = ("{0:N1}" -f $r.ThroughputKEps).PadLeft(14)
    $sps   = ("{0:N1}" -f $r.SnapshotRateKSps).PadLeft(14)
    $avg   = ("{0:N3}" -f $r.AvgPushUs).PadLeft(13)
    $snap  = ("{0:N3}" -f $r.SnapshotPushUs).PadLeft(13)
    $ovr   = (("{0:N2}" -f $r.OverheadRatio) + "x").PadLeft(9)
    Write-Host ("  " + $r.Grammar.PadRight(10) + "  " + "$($r.EventsPerPhrase)".PadLeft(7) + "  " + $thr + "  " + $sps + "  " + $avg + "  " + $snap + "  " + $ovr)
}

Write-Host $div
Write-Host ""
Write-Host "  KEY METRIC: Snapshot push latency = cost of speculative parser clone + EOF push."
Write-Host "  Overhead ratio = snapshot_push_us / avg_push_us."
Write-Host "  A ratio near 1.0x means incremental recognition adds no measurable overhead."
Write-Host ""

# ── Optional CSV export ─────────────────────────────────────────────────────
$csvPath = "$BuildDir\bench_results.csv"
$results | Export-Csv -Path $csvPath -NoTypeInformation
Write-Host "  Results saved to: $csvPath"
Write-Host ""
