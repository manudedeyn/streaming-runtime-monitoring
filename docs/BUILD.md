# Build Guide

## Prerequisites

### 1. Custom GNU Bison (WSL)

The system requires a **custom build of GNU Bison 3.8.2** that includes three extensions not present in the standard release:

- `yypstate_clone` — deep-copy a push-parser state
- `yy_check_valid_prefix` — speculative EOF push into a clone
- `yypstate_set_prefix_callback` — register a callback fired on valid-prefix detection

This binary must be installed inside WSL (Windows Subsystem for Linux) and reachable as `wsl bison`. The build scripts call Bison exclusively through `wsl bison -d -o output.tab.c input.y`.

**To verify:**
```bash
wsl bison --version
# Should output: bison (GNU Bison) 3.8.2.64-8034-modified
```

The stock `bison` from `apt` (Ubuntu 22.04 ships 3.8.2) will work for grammar compilation but will **not** produce the `yypstate_clone`, `yy_check_valid_prefix`, or `yypstate_set_prefix_callback` functions in the generated `.tab.c` files. Grammars compiled with the stock binary will produce parsers that cannot detect phrase boundaries.

### 2. Microsoft Visual C++ (MSVC)

The C sources are compiled with `cl.exe` from the VS 2022 Build Tools. Only the build tools component is required — the full Visual Studio IDE is not needed.

**Install path expected by `build.bat`:**
```
C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat
```

If your installation is at a different path (e.g., `Community` edition instead of `BuildTools`), edit line 4 of `build.bat` accordingly.

**To verify:**
```bat
"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cl /?
```

### 3. PowerShell (for benchmarks)

`scripts/run_bench.ps1` requires PowerShell 5.1+ (included with Windows 10/11). No additional modules are needed.

---

## Repository Layout

```
incremental-bison-test/
│
├── grammar/                  # Source grammars (hand-written)
│   ├── mon.y                 # Order lifecycle grammar
│   ├── tx.y                  # Payment transaction grammar
│   └── pipeline.y            # CI/CD pipeline grammar
│
├── generated/                # Bison output (checked in; regenerate if grammar changes)
│   ├── mon.tab.c             # LALR parser C source (order)
│   ├── mon.tab.h             # Token constants + push-parser API (order)
│   ├── tx.tab.c              # LALR parser C source (tx)
│   ├── tx.tab.h              # Token constants + push-parser API (tx)
│   ├── pipeline.tab.c        # LALR parser C source (pipeline)
│   └── pipeline.tab.h        # Token constants + push-parser API (pipeline)
│
├── include/                  # Interface headers (stable, never grammar-specific)
│   ├── stream_monitor_api.h  # External 4-function ABI (P/Invoke, test drivers)
│   └── stream_grammar.h      # Internal 11-function plugin contract
│
├── src/                      # C sources
│   ├── stream_monitor.c      # Generic runtime (SubjectMap, session lifecycle)
│   ├── mon_plugin.c          # Order grammar plugin
│   ├── tx_plugin.c           # Transaction grammar plugin
│   ├── pipeline_plugin.c     # Pipeline grammar plugin
│   ├── main.c                # Interactive order-grammar test driver
│   └── bench.c               # Grammar-agnostic benchmark driver
│
├── build/                    # Build outputs (not committed)
│   ├── stream_monitor.dll    # Order grammar DLL (for Azure Function)
│   ├── stream_monitor.lib    # Import library
│   ├── stream_test.exe       # Interactive test driver
│   ├── bench_order.exe       # Order benchmark
│   ├── bench_tx.exe          # Transaction benchmark
│   └── bench_pipeline.exe    # Pipeline benchmark
│
├── scripts/                  # PowerShell helper scripts
│   ├── run_bench.ps1         # Multi-grammar benchmark comparison
│   ├── demo.ps1              # Simple local demo
│   ├── demo_bulk.ps1         # 50-order sequential demo (Azure)
│   └── demo_eventhub.ps1     # Concurrent 6-job demo (Azure)
│
└── build.bat                 # Master build script (all targets)
```

---

## Build Steps

### Option A: Build Everything (Recommended)

Run `build.bat` from the repository root. Open a regular Command Prompt (not a Developer Command Prompt — the batch file calls `vcvars64.bat` itself):

```bat
cd C:\Users\manud\Test\incremental-bison-test
build.bat
```

`build.bat` performs these steps in order:

1. **Calls `vcvars64.bat`** — sets up the MSVC compiler environment (`PATH`, `INCLUDE`, `LIB`)
2. **Regenerates all three grammars** via `wsl bison`:
   - `grammar/mon.y` → `generated/mon.tab.c` + `generated/mon.tab.h`
   - `grammar/tx.y` → `generated/tx.tab.c` + `generated/tx.tab.h`
   - `grammar/pipeline.y` → `generated/pipeline.tab.c` + `generated/pipeline.tab.h`
3. **Builds `stream_monitor.dll`** — order grammar DLL for the Azure Function App (dynamic library, exports 4 functions)
4. **Builds `stream_test.exe`** — interactive order-grammar test driver (static link)
5. **Builds `bench_order.exe`** — order grammar benchmark (static link, separate `/Fo:build\bo\`)
6. **Builds `bench_tx.exe`** — transaction grammar benchmark (static link, `/Fo:build\bt\`)
7. **Builds `bench_pipeline.exe`** — pipeline grammar benchmark (static link, `/Fo:build\bp\`)

The `/Fo:build\sub\` subdirectory per target is required because all three benchmark executables link against files with the same name (`bench.c`, `stream_monitor.c`) — without separate output directories, `.obj` files from one target would overwrite those from another.

**Expected output on success:**
```
--- Running Bison: order grammar ---
--- Running Bison: tx grammar ---
--- Running Bison: pipeline grammar ---
--- Building stream_monitor.dll ---
--- Building stream_test.exe ---
--- Building bench_order.exe ---
--- Building bench_tx.exe ---
--- Building bench_pipeline.exe ---

--- Done ---
  DLL       : build\stream_monitor.dll
  Test      : build\stream_test.exe
  Bench     : build\bench_order.exe
             build\bench_tx.exe
             build\bench_pipeline.exe
```

### Option B: Calling from PowerShell / bash

`build.bat` can be invoked from PowerShell or a bash shell, but capturing its output correctly requires care.

**From PowerShell:**
```powershell
cmd /c build.bat
```

**From bash (WSL or Git Bash):**
Direct `cmd /c build.bat` in bash may not display output. Use a helper PowerShell script:

```powershell
# C:\tmp\runbuild.ps1
$ErrorActionPreference = 'Continue'
$out = cmd /c "cd /d C:\Users\manud\Test\incremental-bison-test && build.bat" 2>&1
$out | ForEach-Object { Write-Host $_ }
```

```bash
powershell -ExecutionPolicy Bypass -File /c/tmp/runbuild.ps1
```

### Option C: Regenerate Grammar Only

If you change a grammar file and want to regenerate without a full rebuild:

```bat
wsl bison -d -o generated/mon.tab.c grammar/mon.y
wsl bison -d -o generated/tx.tab.c grammar/tx.y
wsl bison -d -o generated/pipeline.tab.c grammar/pipeline.y
```

After regeneration, rebuild only the affected targets using the relevant `cl.exe` commands from `build.bat`.

---

## Running the Tests

### Interactive Test Driver

```bat
build\stream_test.exe
```

Reads order-grammar events from stdin (one per line) and prints parse results. Event names must match the token set: `ORDER_CREATED`, `PAYMENT_AUTHORIZED`, `INVENTORY_RESERVED`, `SHIPMENT_CREATED`, `ORDER_COMPLETED`, `PAYMENT_DECLINED`, `ORDER_CANCELLED`.

Example session:
```
ORDER_CREATED
PAYMENT_AUTHORIZED
INVENTORY_RESERVED
SHIPMENT_CREATED
ORDER_COMPLETED
>>> Snapshot: {"totalPhrases":1,...}
```

### Benchmarks

Run individual benchmarks:
```bat
build\bench_order.exe
build\bench_tx.exe
build\bench_pipeline.exe
```

Run all three with a comparison table:
```powershell
powershell -ExecutionPolicy Bypass -File scripts\run_bench.ps1
```

Results are saved to `build\bench_results.csv`.

---

## Compiler Flags Reference

### DLL Build (`stream_monitor.dll`)

```bat
cl /nologo /MD /W3 /DSTREAM_MONITOR_EXPORTS ^
   src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /LD /Fe:build\stream_monitor.dll ^
   /Fo:build\ ^
   /link /IMPLIB:build\stream_monitor.lib
```

| Flag | Meaning |
|---|---|
| `/MD` | Link against MSVC runtime DLL (`msvcrt.dll`) — required for interop with .NET P/Invoke |
| `/W3` | Warning level 3 (standard warnings) |
| `/DSTREAM_MONITOR_EXPORTS` | Activates `__declspec(dllexport)` on the 4 API functions in `stream_monitor_api.h` |
| `/LD` | Build as DLL |
| `/Fe:build\stream_monitor.dll` | Output DLL path |
| `/Fo:build\` | Object file output directory |
| `/link /IMPLIB:...` | Generate import library for static linking of callers |

### Static Executable Build (test driver, benchmarks)

```bat
cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
   src\bench.c src\stream_monitor.c src\mon_plugin.c generated\mon.tab.c ^
   /I generated /I include ^
   /Fe:build\bench_order.exe ^
   /Fo:build\bo\
```

| Flag | Meaning |
|---|---|
| `/DSTREAM_MONITOR_STATIC` | Suppresses `__declspec(dllexport/dllimport)` — functions are linked statically |
| `/Fe:...` | Output executable path |
| `/Fo:build\bo\` | Object files go in a grammar-specific subdirectory (avoids `.obj` name collisions) |

### Include Paths

| Path | What it provides |
|---|---|
| `/I generated` | `mon.tab.h`, `tx.tab.h`, `pipeline.tab.h` — token constants, `YYSTYPE`, push-parser API |
| `/I include` | `stream_monitor_api.h`, `stream_grammar.h` |

---

## Adding a New Grammar

1. **Write the grammar** in `grammar/<name>.y`. Follow the conventions in [PLUGIN_INTERFACE.md](PLUGIN_INTERFACE.md), particularly the sections on grammar action safety and the prohibition on reading attributes inside the speculative callback.

2. **Choose a Bison API prefix** with `%define api.prefix {<prefix>}`. The prefix determines the generated function names: `<prefix>pstate_new`, `<prefix>push_parse`, etc. For prefix `foo`, the parser state type is `foopstate` (prefix + `pstate`).

3. **Run Bison:**
   ```bat
   wsl bison -d -o generated/<name>.tab.c grammar/<name>.y
   ```

4. **Write the plugin** `src/<name>_plugin.c`. The complete 11-function interface is documented in [PLUGIN_INTERFACE.md](PLUGIN_INTERFACE.md). Start from `src/tx_plugin.c` as the simplest example.

5. **Add benchmark support** by implementing the two additional functions in the plugin:
   ```c
   const char *stream_grammar_name(void) { return "<name>"; }
   const char **stream_grammar_bench_events(void) {
       static const char *events[] = { "TOKEN_A", "TOKEN_B", ..., NULL };
       return events;
   }
   ```

6. **Add build targets** to `build.bat`:
   ```bat
   echo --- Running Bison: <name> grammar ---
   wsl bison -d -o generated/<name>.tab.c grammar/<name>.y
   if errorlevel 1 ( echo Bison [<name>] failed & exit /b 1 )

   echo --- Building bench_<name>.exe ---
   if not exist build\b<n> mkdir build\b<n>
   cl /nologo /MD /W3 /DSTREAM_MONITOR_STATIC ^
      src\bench.c src\stream_monitor.c src\<name>_plugin.c generated\<name>.tab.c ^
      /I generated /I include ^
      /Fe:build\bench_<name>.exe ^
      /Fo:build\b<n>\
   if errorlevel 1 ( echo bench_<name> build failed & exit /b 1 )
   ```

---

## Troubleshooting

### `pippstate` vs `pipstate` (type not found)

**Symptom:** `pipeline_plugin.c` fails to compile with errors like `'pipstate': undeclared identifier`.

**Cause:** Bison with `%define api.prefix {pip}` generates type names by appending `pstate` to the prefix: `pip` + `pstate` = `pippstate` (double 'p'). This is the standard Bison naming rule for all prefixes — the prefix is literally prepended to the standard name `pstate`. There is no special-casing for vowels or consonants.

**Fix:** Use `pippstate` (double 'p') everywhere in `pipeline_plugin.c`:
```c
void *stream_grammar_new_parser(void) { return pippstate_new(); }
void  stream_grammar_delete_parser(void *ps) { pippstate_delete((pippstate *)ps); }
int   stream_grammar_push_event(void *ps, ...) {
    int rc = pippush_parse((pippstate *)ps, ...);
    ...
}
```

Similarly, the callback type is `void (*yyprefix_callback_t)(pippstate *live, pippstate *completed, PIPSTYPE const *result)`.

### `vcvars64.bat` Not Found

**Symptom:** `build.bat` fails immediately with a path error.

**Cause:** VS 2022 Build Tools are not installed, or installed to a non-default path.

**Fix:** Find the actual `vcvars64.bat` path:
```bat
dir /s "C:\Program Files*\vcvars64.bat"
```
Update line 4 of `build.bat` with the correct path.

### Bison Produces Standard (Non-Extended) Output

**Symptom:** `stream_grammar_push_event` in the plugin gets a compile error because `yypstate_set_prefix_callback`, `yypstate_clone`, or related types/functions are missing from `generated/*.tab.h`.

**Cause:** The grammar was regenerated with the standard (unmodified) `bison` binary instead of the custom extended build.

**Fix:** Verify the custom Bison build is accessible:
```bash
wsl bison --version
# Must show: bison (GNU Bison) 3.8.2.64-8034-modified
# NOT: bison (GNU Bison) 3.8.2
```

If the standard bison is installed at `/usr/bin/bison`, the custom build should be installed to a path that takes precedence (e.g., `/usr/local/bin/bison`). Check with:
```bash
wsl which bison
wsl ls -la $(wsl which bison)
```

### `STREAM_MONITOR_STATIC` / `STREAM_MONITOR_EXPORTS` Conflicts

**Symptom:** `C4005: STREAM_MONITOR_STATIC: macro redefinition` warning, or functions are imported/exported incorrectly.

**Cause:** `#define STREAM_MONITOR_STATIC` or `#define STREAM_MONITOR_EXPORTS` appears in a `.c` source file **in addition to** being passed via the `/D` compiler flag in `build.bat`.

**Fix:** Remove the `#define` from the `.c` file. The macro must be set only via the compiler flag, not in the source. The `bench.c` and `main.c` files must contain neither `#define STREAM_MONITOR_STATIC` nor `#define STREAM_MONITOR_EXPORTS`; the correct definition is injected by the build command (`/DSTREAM_MONITOR_STATIC` or `/DSTREAM_MONITOR_EXPORTS`).

### Hash Map Full (`STREAM_PUSH_REJECT` for Valid Events)

**Symptom:** `bench.c` reports fewer snapshots than expected, or `stream_test.exe` rejects events that should be valid.

**Cause:** More than 256 unique `subject_id` strings have been pushed to a single session. The `SubjectMap` has 256 slots and never removes completed/dead subjects; once all slots are occupied, `map_get_or_create` returns `NULL` for any new subject.

**Fix for benchmarks:** Ensure `SUBJECTS_PER_WAVE < 256` in `bench.c` (current value: 100).

**Fix for test drivers:** Use a fresh session (`stream_session_create`) for each bounded batch of subjects. Do not push an unbounded number of unique subjects to a single session.

### PowerShell Execution Policy

**Symptom:** `scripts\run_bench.ps1` fails with `running scripts is disabled on this system`.

**Fix:**
```powershell
powershell -ExecutionPolicy Bypass -File scripts\run_bench.ps1
```

Or set the policy permanently for the current user:
```powershell
Set-ExecutionPolicy -Scope CurrentUser -ExecutionPolicy RemoteSigned
```

### `cmd /c build.bat` Produces No Output from bash

**Symptom:** Running `cmd /c build.bat` from Git Bash or WSL bash completes silently with no output.

**Cause:** Windows CMD's stdout is not reliably captured through bash's `2>&1` pipe in this environment.

**Workaround:** Write a small PowerShell wrapper and call it:
```powershell
# C:\tmp\runbuild.ps1
$ErrorActionPreference = 'Continue'
$out = cmd /c "cd /d C:\Users\manud\Test\incremental-bison-test && build.bat" 2>&1
$out | ForEach-Object { Write-Host $_ }
```
```bash
powershell -ExecutionPolicy Bypass -File /c/tmp/runbuild.ps1
```
