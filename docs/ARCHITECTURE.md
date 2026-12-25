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
    trimmed). Candidates are sorted by CPU then RSS then pid; the output is a
    union of the top 40 CPU candidates and the largest-RSS candidates (up to
    `MON_MAX_PROCS`, 64) so the UI can sort by either metric, while the true
    count is kept in `process_count`. For each returned process
    `/proc/<pid>/cmdline` is read with a bounded raw read (NULs become
    spaces, collapsed and sanitized, 159-byte limit) and falls back to the
    process name when empty or unreadable. The per-pid table is replaced only after a complete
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

- A single static `App` holds the window, labels, drawing areas, sampler
  state, preferences (`Prefs`) and theme pointer (`UiTheme`). Four built-in
  HUD themes (Rose, Aurora, Amber, Ice) are hex palettes used both by a
  generated GtkCssProvider and by the Cairo renderer through `parse_hex`.
- **Preferences** — loaded at startup from `<config>/atlas-monitor/monitor.conf`
  (`XDG_CONFIG_HOME`, else `~/.config`) with strict value checks, defaults
  applied first; changes are saved with `g_file_set_contents` after
  `g_mkdir_with_parents`. The header gear button opens a GtkPopover with
  refresh rate, theme and per-core visibility controls; the timer is
  restarted on a rate change and the CSS provider reloaded on a theme change.
- **Layout** — header bar (title, gear Preferences popover, Pause toggle), a
  3×2 grid of CSS cards (CPU, Memory, Swap, Network, Uptime, Processes) with
  Cairo meter strips under CPU/Memory/Swap, three equal-width Cairo panels
  (CPU %, Memory %, Network rx/tx history, 120 samples each), a Cairo
  per-core tile grid, a process panel (title, search entry, custom-drawn
  table, selected-process detail line) and a bottom status line for the
  ATLAS constellation summary.
- **Rendering** — graphs draw rounded panels, grid lines, smoothed cubic
  curves with linear-gradient fills, a latest-point dot and Pango labels;
  network curves auto-scale to the history peak. Core tiles wrap into rows
  by width and colour by load. The process table draws header/sort arrows,
  alternating rows, selected-row highlight, CPU/MEM usage bars behind the
  cells, a Pango-ellipsized name column and a drawn scrollbar thumb.
- **Process interaction** — `rebuild_matches` periodically filters/sorts the
  tracked union into `App.matches` (case-folded name/cmd/PID match, insertion
  sort by the selected column/direction, selection preserved by PID).
  Header clicks set the sort, row clicks and Up/Down/PageUp/PageDown/Home/End
  select a row, the wheel scrolls, and the detail line shows PID, state, CPU,
  RSS and command line. Sort preferences are persisted.
- **Sampling** — `do_sample` calls `mon_sample` once immediately when the
  window opens and then from a `g_timeout_add` timer using
  `prefs.refresh_ms`. Each success pushes CPU/memory/network rx/tx into fixed
  120-sample histories (`memmove` shift), rebuilds process matches, updates
  labels, queues redraws, writes status JSON with state `live` or `paused`,
  and while paused refreshes the mesh line. A failed sample shows the error
  without discarding previous values.
- **Pausing** — the Pause/Resume toggle sets `app->paused`; pausing writes
  `state:"paused"`, keeps the cards frozen and shows a hint. Resuming writes
  `live` and samples immediately; the next delta spans the paused gap.
- **Filter** — a `GtkSearchEntry` stores a bounded (96-char) needle in
  `App.filter`; `search-changed` rebuilds matches from the cached sample
  without resampling. `stop-search` (Esc) clears the field, re-renders and
  returns focus to the process drawing area, which is `can-focus`; startup
  focus lands there too so Space/F/S/arrow/q/Ctrl+Q work as window shortcuts
  until the entry is focused, and `key_cb` ignores keys (except Ctrl+Q/F)
  while the entry is focused.
- **Shutdown** — cancels the timer, removes `status.json`, frees the sampler
  state (process tables), the CSS provider and quits the GTK loop.

## Tests

`tests/test_core.c` links only the core and builds a fake proc directory:
helper formatting/escaping, bounded reads and atomic writes, first-sample
zeros, second-sample CPU/per-core/per-process/network deltas (with a new pid
and a vanished pid), zero-interval behaviour, missing `MemAvailable`
fallback, missing-root and NULL handling, report text/JSON, status
write/remove, the 64-process candidate cap with RSS ordering, and mesh
parsing for live, no-pid, dead-pid and malformed entries. The UI layer
(preferences persistence, themes, sorting, filter, command-line detail) is
checked with the built binary under Xvfb.
