# ATLAS Monitor architecture

ATLAS Monitor is split into a display-free C99 core under `src/core/` and an
optional GTK3/Cairo UI under `src/ui/`. The CLI in `src/main.c` links the core
with either the GTK UI or a small stub when GTK3 is unavailable.

## Core modules

- **`monitor.c` / `monitor.h`** — the `/proc` sampler. `mon_sample` takes the
  current `CLOCK_MONOTONIC` time and calls `mon_sample_at`, which reads:
  - `stat` — aggregate `cpu` line and per-core `cpuN` lines. Total ticks are
    the sum of the first 8 fields and idle is `idle + iowait`. Rates are
    computed from deltas against the previous sample; the first sample and
    any zero/non-increasing interval report `0.0`.
  - `meminfo` — `MemTotal`, `MemAvailable` (fallback `MemFree + Buffers +
    Cached`), `SwapTotal`, `SwapFree`; values are clamped and percentages
    derived. A missing or unreadable `meminfo` fails the sample.
  - `loadavg` and `uptime` — optional; parsed with `sscanf`, missing files
    leave zeros.
  - `net/dev` — sums `rx_bytes` and `tx_bytes` across all non-`lo`
    interfaces and computes rates from deltas.
  - `proc/<pid>/stat` — every numeric directory is read through a size-limited
    reader and parsed with a `strrchr(')')` split so names with spaces and
    parentheses keep working. CPU time is `utime + stime`; start time
    (`field 22`) is kept with the pid so a reused pid gets no bogus delta.
    Per-process CPU is `delta_ticks / CLK_TCK / dt * 100`, capped at
    `100 * ncpu`. Names are sanitized (control bytes replaced, invalid UTF-8
    trimmed). Candidates are sorted by CPU then RSS then pid; the top
    `MON_MAX_PROCS` (64) are returned while the true count is kept in
    `process_count`. The per-pid table is replaced only after a complete
    walk; allocation failure keeps the old table.
  All reads use the shared bounded small-file reader; every allocation is
  checked and the snapshot is a plain value struct copied by the caller.
- **`util.c` / `util.h`** — byte/number formatting, strict UTF-8 validation
  and safe output (`mon_write_utf8`, `mon_json_string` with `\ufffd` for
  invalid bytes), bounded small-file reads (reject non-regular files, >max,
  NUL bytes), `mon_mkdir_p` and `mon_write_atomic` (temp file + fchmod +
  fsync + rename, preserving existing mode).
- **`json.c` / `json.h`** — shared flat-object JSON field extraction:
  validates the whole document (strings decoded, nested values skipped with a
  depth limit, trailing garbage rejected) plus a string writer that delegates
  to the validated escaper.
- **`report.c` / `report.h`** — text snapshot (aligned CPU/memory/network/
  uptime lines and a PID/CPU/RSS/state/name table) and a contract-v1 JSON
  snapshot with `present:true/false`.
- **`status.c` / `status.h`** — builds the contract-v1 status JSON in memory
  and writes it atomically to `<cache>/atlas-monitor/status.json`; removes it
  on exit; `--status` prints the stored file (or `present:false`) without
  validating its contents beyond the bounded read.
- **`mesh.c` / `mesh.h`** — passive, read-only reader for sibling contract-v1
  status files (`atlas-terminal`, `atex`, `atfind`, `atlas-edit`,
  `atlas-disk`) under the cache root. Reads are bounded to 64 KiB, parse
  through `json.c`, require a matching `node` id and `present:true`, and treat
  dead pids as absent (AT-Find is allowed to have no pid). Produces a compact
  statusline summary, multiline details, structured JSON and the `--mesh`
  text output. Nothing is polled or spawned.

## UI (`src/ui/monitor_ui.c`)

- A single static `App` holds the window, labels, drawing areas and the
  sampler state.
- Layout: a header bar (title, Pause toggle, close), a 3×2 grid of value
  cards (CPU, Memory, Swap, Network, Uptime, Processes), two `GtkDrawingArea`
  history graphs (CPU %, Memory %), a per-core bar strip, a filter field and
  8-row process grid (PID, CPU%, RSS, S, NAME), and a bottom status line for
  the ATLAS
  constellation summary with a tooltip of per-node details.
- **Sampling** — `do_sample` calls `mon_sample` once immediately when the
  window opens and then from a one-second `g_timeout_add` timer. Each success
  pushes the CPU and memory percentages into fixed 120-sample ring-like
  histories (shifting via `memmove`), updates all labels, queues redraws of
  the graphs and core strip, writes status JSON with state `live` or
  `paused`, and while paused refreshes the mesh line. A failed sample shows
  the error in the status line without discarding the previous values.
- **Pausing** — the Pause/Resume toggle sets `app->paused`; pausing writes
  `state:"paused"`, keeps the cards frozen and shows a hint. Resuming writes
  `live` and samples immediately; the next delta spans the paused gap, so CPU
  percentages average over that longer interval instead of spiking.
- **Rendering** — the graph renderer paints a dark panel, faint grid lines,
  an under-curve fill and a 1.8 px stroke scaled to 0–100 %, with a Pango
  title showing the metric and current value. The core strip divides the
  width into up to 64 bars and colours each by load (blue to red) with
  clamped percentages.
- **Process filter** — a `GtkSearchEntry` above the table stores a bounded
  (96-char) needle in `App.filter`; `update_cards` case-folds the needle and
  each tracked process name with `g_utf8_casefold` (no locale-dependent
  `strcasestr`), collects matching indices and fills the 8 visible rows.
  `search-changed` re-renders from the cached sample without resampling;
  `stop-search` (Esc) clears the field, re-renders and moves keyboard focus
  to the core strip (a `can-focus` `GtkDrawingArea`). Startup focus also lands
  there, so Space/q/Ctrl+Q remain window shortcuts until the field is
  clicked, and `key_cb` ignores Space/q/Esc while the entry is focused (only
  Ctrl+Q still quits from the field).
- **Shutdown** — cancels the timer, removes `status.json`, frees the sampler
  state (process tables) and quits the GTK loop.

## Tests

`tests/test_core.c` links only the core and builds a fake proc directory:
helper formatting/escaping, bounded reads and atomic writes, first-sample
zeros, second-sample CPU/per-core/per-process/network deltas (with a new pid
and a vanished pid), zero-interval behaviour, missing `MemAvailable`
fallback, missing-root and NULL handling, report text/JSON, status
write/remove, the 64-process candidate cap with RSS ordering, and mesh
parsing for live, no-pid, dead-pid and malformed entries.
