@echo off
setlocal

call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1

:: ════════════════════════════════════════════════════════════════════
::  Step 1: regenerate all grammars via WSL bison
:: ════════════════════════════════════════════════════════════════════

echo --- Running Bison: order grammar ---
wsl bison -d -o generated/mon.tab.c grammar/mon.y
if errorlevel 1 ( echo Bison [order] failed & exit /b 1 )

echo --- Running Bison: tx grammar ---
wsl bison -d -o generated/tx.tab.c grammar/tx.y
if errorlevel 1 ( echo Bison [tx] failed & exit /b 1 )

echo --- Running Bison: pipeline grammar ---
wsl bison -d -o generated/pipeline.tab.c grammar/pipeline.y
if errorlevel 1 ( echo Bison [pipeline] failed & exit /b 1 )

echo --- Running Bison: pipeline_full grammar ---
wsl bison -d -o generated/pipeline_full.tab.c grammar/pipeline_full.y
if errorlevel 1 ( echo Bison [pipeline_full] failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Step 1b: regenerate order grammar with STOCK Bison 3.8.2
::  Used only by bench_baseline.exe (external baseline).
:: ════════════════════════════════════════════════════════════════════

if not exist generated_stock mkdir generated_stock

echo --- Running stock Bison 3.8.2: order grammar (baseline) ---
wsl /usr/bin/bison -d -o generated_stock/mon.tab.c grammar/mon.y
if errorlevel 1 ( echo Stock Bison [order] failed & exit /b 1 )

echo --- Running stock Bison 3.8.2: pipeline_full grammar (baseline) ---
wsl /usr/bin/bison -d -o generated_stock/pipeline_full.tab.c grammar/pipeline_full.y
if errorlevel 1 ( echo Stock Bison [pipeline_full] failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Step 2: build stream_monitor.dll  (order grammar, for Azure Function)
:: ════════════════════════════════════════════════════════════════════

echo --- Building stream_monitor.dll ---
cl /nologo /MD /W3 /DSTREAM_MONITOR_EXPORTS ^
   src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /LD /Fe:build\stream_monitor.dll ^
   /Fo:build\ ^
   /link /IMPLIB:build\stream_monitor.lib
if errorlevel 1 ( echo DLL build failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Step 3: build interactive test driver  (order grammar)
:: ════════════════════════════════════════════════════════════════════

echo --- Building stream_test.exe ---
if not exist build\st mkdir build\st
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\main.c src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /Fe:build\stream_test.exe ^
   /Fo:build\st\
if errorlevel 1 ( echo stream_test build failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Step 4: build benchmark executables  (one per grammar)
::
::  Each bench_*.exe statically links bench.c + stream_monitor.c +
::  <grammar>_plugin.c + generated/<grammar>.tab.c.
::  Separate /Fo: subdirectories prevent .obj name collisions.
:: ════════════════════════════════════════════════════════════════════

echo --- Building bench_order.exe ---
if not exist build\bo mkdir build\bo
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\bench.c src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /Fe:build\bench_order.exe ^
   /Fo:build\bo\
if errorlevel 1 ( echo bench_order build failed & exit /b 1 )

echo --- Building bench_tx.exe ---
if not exist build\bt mkdir build\bt
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\bench.c src\stream_monitor.c src\tx_plugin.c generated\tx.tab.c ^
   /I generated /I include ^
   /Fe:build\bench_tx.exe ^
   /Fo:build\bt\
if errorlevel 1 ( echo bench_tx build failed & exit /b 1 )

echo --- Building bench_pipeline.exe ---
if not exist build\bp mkdir build\bp
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\bench.c src\stream_monitor.c src\pipeline_plugin.c generated\pipeline.tab.c ^
   /I generated /I include ^
   /Fe:build\bench_pipeline.exe ^
   /Fo:build\bp\
if errorlevel 1 ( echo bench_pipeline build failed & exit /b 1 )

echo --- Building bench_pipeline_full.exe ---
if not exist build\bpf mkdir build\bpf
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\bench.c src\stream_monitor.c src\pipeline_full_plugin.c generated\pipeline_full.tab.c ^
   /I generated /I include ^
   /Fe:build\bench_pipeline_full.exe ^
   /Fo:build\bpf\
if errorlevel 1 ( echo bench_pipeline_full build failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Step 5: external baseline (stock GNU Bison 3.8.2)
::
::  Links bench_baseline.c against generated_stock/mon.tab.c (no streaming
::  runtime). Measures pure batch-parser cost as an external comparison
::  point for the streaming variant's throughput.
:: ════════════════════════════════════════════════════════════════════

echo --- Building bench_baseline.exe (stock Bison) ---
if not exist build\bb mkdir build\bb
cl /nologo /MD /W3 ^
   src\bench_baseline.c generated_stock\mon.tab.c ^
   /I generated_stock ^
   /Fe:build\bench_baseline.exe ^
   /Fo:build\bb\
if errorlevel 1 ( echo bench_baseline build failed & exit /b 1 )

echo --- Building bench_pipeline_full_baseline.exe (stock Bison, 21-event) ---
if not exist build\bpfb mkdir build\bpfb
cl /nologo /MD /W3 ^
   src\bench_pipeline_full_baseline.c generated_stock\pipeline_full.tab.c ^
   /I generated_stock ^
   /Fe:build\bench_pipeline_full_baseline.exe ^
   /Fo:build\bpfb\
if errorlevel 1 ( echo bench_pipeline_full_baseline build failed & exit /b 1 )

echo --- Building bench_pipeline_full_stream_baseline.exe (stock Bison, buffer-and-retry) ---
if not exist build\bpfs mkdir build\bpfs
cl /nologo /MD /W3 ^
   src\bench_pipeline_full_stream_baseline.c generated_stock\pipeline_full.tab.c ^
   /I generated_stock ^
   /Fe:build\bench_pipeline_full_stream_baseline.exe ^
   /Fo:build\bpfs\
if errorlevel 1 ( echo bench_pipeline_full_stream_baseline build failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Step 6: automated correctness/robustness suite + batch oracle
:: ════════════════════════════════════════════════════════════════════

echo --- Building robustness_test.exe ---
if not exist build\rt mkdir build\rt
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\robustness_test.c src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /Fe:build\robustness_test.exe ^
   /Fo:build\rt\
if errorlevel 1 ( echo robustness_test build failed & exit /b 1 )

echo --- Building oracle_diff.exe ---
if not exist build\od mkdir build\od
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\oracle_diff.c src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /Fe:build\oracle_diff.exe ^
   /Fo:build\od\
if errorlevel 1 ( echo oracle_diff build failed & exit /b 1 )

echo --- Building stock_diff.exe (streaming via DLL vs stock Bison 3.8.2) ---
:: Streaming side comes from stream_monitor.dll (its mon* parser symbols stay
:: inside the DLL), so the statically linked stock parser (generated_stock)
:: does not collide. Requires build\stream_monitor.lib from Step 2.
if not exist build\sd mkdir build\sd
cl /nologo /MD /W3 ^
   src\stock_diff.c generated_stock\mon.tab.c build\stream_monitor.lib ^
   /I generated_stock /I include ^
   /Fe:build\stock_diff.exe ^
   /Fo:build\sd\
if errorlevel 1 ( echo stock_diff build failed & exit /b 1 )

:: ════════════════════════════════════════════════════════════════════
::  Summary
:: ════════════════════════════════════════════════════════════════════

echo.
echo --- Done ---
echo   DLL       : build\stream_monitor.dll
echo   Test      : build\stream_test.exe
echo   Bench     : build\bench_order.exe
echo              build\bench_tx.exe
echo              build\bench_pipeline.exe
echo   Baseline  : build\bench_baseline.exe  (stock Bison 3.8.2)
echo   Robust    : build\robustness_test.exe
echo   Oracle    : build\oracle_diff.exe
echo   StockDiff : build\stock_diff.exe  (streaming vs stock Bison 3.8.2)
echo.
echo   Run all benchmarks:  powershell -File scripts\run_bench.ps1
