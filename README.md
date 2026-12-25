# ATLAS Monitor

A small, fast system monitor for the ATLAS desktop, written from scratch in
C99 with only GTK3, Cairo and Pango for the window.

![ATLAS Monitor showing CPU, memory, swap, network, per-core load, history graphs, top processes and the ATLAS constellation line](docs/atlas-monitor.png)

ATLAS Monitor does not call `top`, `free`, `ps`, `vnstat` or any desktop
monitor library. The `/proc` parser, rate calculator, per-process CPU
accounting, history graphs, JSON writer and status/mesh code are its own.

## What makes it different

- **Own `/proc` sampler, no daemon** — one event-driven window (or a one-shot
  CLI sample). Nothing is polled when the window is closed and no helper
  process is started.
- **Honest rates** — CPU, per-core, per-process and network rates are computed
  from counter deltas between samples, so the first sample shows zeros instead
  of a made-up spike. A zero-length interval yields zero rates.
- **Per-process accounting that survives pid reuse** — each process's CPU time
  is tracked together with its start time from `/proc/<pid>/stat`; a new
  process reusing an old pid starts from zero.
- **Bounded work** — `/proc` reads are size-limited and NUL-checked; process
  names and command lines are sanitized for control bytes and invalid UTF-8;
  the tracked set is a union of the top 40 CPU processes and the largest-RSS
  processes (up to 64 total), while the true process count is reported.
- **Sortable process table** — click any header (PID, CPU %, MEMORY, NAME) or
  press **S** to cycle the sort; the selected row can be moved with the arrow
  keys / PageUp / PageDown, and the detail line shows its PID, state, CPU,
  RSS and full command line from `/proc/<pid>/cmdline` (falling back to the
  process name).
- **Process filter** — type in the filter field to show only tracked
  processes whose name, command line or PID contains the text (UTF-8 aware,
  case-insensitive); the `PROCESSES` card shows how many match. Esc clears
  the filter and returns to the window shortcuts.
- **Live HUD with Cairo** — CPU, memory and network history graphs (120
  samples), a per-core tile grid, usage bars behind the process numbers and
  rounded dark cards are drawn with the tool's own renderer, no chart library.
  Four accent themes (Rose, Aurora, Amber, Ice) are available in Preferences.
- **Preferences** — the gear button opens a popover to change the refresh
  rate (0.5/1/2/5 s), HUD theme and per-core panel visibility. Preferences are
  validated and saved to `$XDG_CONFIG_HOME/atlas-monitor/monitor.conf` (else
  `~/.config/atlas-monitor/monitor.conf`); sorting choices are saved too.
- **Pause and resume** — Space or the Pause button freezes sampling, keeps the
  last reading on screen, and publishes `state:"paused"`; resume samples
  immediately, averaging rates over the whole paused gap.
- **Constellation-aware** — publishes a contract-v1 `status.json`, shows
  sibling ATLAS nodes (Terminal, ATEX, AT-Find, Edit, Disk) passively from
  their status files, and has `--status`/`--mesh` CLI views.
- **Safe by default** — validated JSON output (invalid UTF-8 escaped), bounded
  reads of sibling status files, atomic state writes, and dead pids or
  malformed status files fail closed.

## Build and run

Needs a C99 compiler, `make`, `pkg-config` and GTK3 development headers
(`gtk+-3.0`). Without GTK3 the CLI still builds and `--ui` reports that the
window is unavailable.

```sh
make                  # builds ./atlas-monitor
make test             # core self-tests, no display or GTK needed
./atlas-monitor --help
./atlas-monitor --ui
sudo make install     # /usr/local/bin/atlas-monitor, desktop entry and icon
```

## Usage

```sh
atlas-monitor                      # one text snapshot
atlas-monitor --json | jq .        # one snapshot as JSON
atlas-monitor --ui                 # live window
atlas-monitor --status --json      # published contract-v1 status
atlas-monitor --mesh               # sibling ATLAS nodes (text)
atlas-monitor --mesh --json        # sibling ATLAS nodes (JSON)
```

Options: `--ui`, `--json`, `--status [--json]`, `--mesh [--json]`,
`--version`, `--help`.

The text snapshot prints CPU (total, cores, load average), memory, swap,
network rates and totals, uptime, process count and the top processes by CPU
then RSS. The JSON snapshot has `node`, `contract`, `version`, `present`,
`cpu`, `ncpu`, `per_cpu`, `load`, `uptime`, `procs`, `running`,
`process_count`, `mem_*`, `swap_*`, `net_*` and `top` (pid, name, cpu, rss_kb,
state).

### Window controls

- **Filter processes** — click the filter field, press **F** or **/** to
  focus it and type to narrow the table; **Esc** clears it and moves focus
  back to the window (typing `q` or Space in the field edits the filter
  instead of pausing or closing).
- **Sort processes** — click a column header to sort by PID, CPU %, memory or
  name; click again to reverse. **S** cycles the sort columns.
- **Select/inspect** — click a row or use **Up/Down/PageUp/PageDown/Home/End**;
  the line below the table shows the command line of the selected process.
  The mouse wheel scrolls the table when there are more matches than rows.
- **Pause / Resume** button or **Space** freezes and resumes sampling.
- **q**, **Ctrl+Q** or **Esc** closes the window (when the filter is not
  focused).
- The bottom status line shows the sibling ATLAS constellation summary when
  other nodes are present; hover it for per-node details (path, branch, theme,
  version, indexed files, scan state).

Sampling happens on a GLib timer on the main loop (once per second by
default, configurable in Preferences); the read is small and there is no
worker thread. `focus-in` refreshes the passive mesh
line, and the mesh is read only at startup, on focus, and on pause/resume.

## Integration

ATLAS Monitor is a node in the ATLAS constellation (contract v1).

**Publishes:** while the window is open, `<cache>/atlas-monitor/status.json`
is written atomically (`ATLAS_CACHE_DIR`, else `XDG_CACHE_HOME`, else
`~/.cache`):

```json
{"node":"atlas-monitor","contract":1,"version":"0.3.0","present":true,"pid":1234,
 "updated":1700000000,"state":"live","cpu":12.50,"ncpu":4,"mem_pct":31.80,
 "mem_used_kb":2535800,"mem_total_kb":7972040,"swap_pct":18.60,"load":1.54,
 "load1":1.66,"load2":1.69,"procs":213,"running":5,"uptime":121133.50,
 "net_rx_rate":1788.50,"net_tx_rate":4553.20}
```

`state` is `live` while sampling and `paused` while paused. The file is
removed on exit, and `--status --json` prints it (or a `present:false`
object).

**Consumes (optional):** the window's bottom line and `--mesh` read the
contract-v1 status files of sibling nodes — ATLAS Terminal, ATEX, AT-Find,
ATLAS Edit and ATLAS Disk — from the same cache root at startup/focus only.
Dead pids, malformed JSON and wrong node ids fail closed; AT-Find is allowed
to have no pid. Nothing is polled or spawned.

**One-line hooks for other nodes:**

```sh
atlas-monitor --status --json   # {"node":"atlas-monitor","contract":1,...,"present":true|false}
atlas-monitor --mesh --json     # {"node":"atlas-monitor",...,"mesh":{...}}
```

## Limitations in 0.3.0

- Linux `/proc` only; there is no support for other operating systems or
  non-procfs mounts beyond pointing `ATLAS_MONITOR_PROC` at a proc-shaped
  directory (used by the tests).
- Network totals sum all non-loopback interfaces from `/proc/net/dev`; there
  is no per-interface selection, and interfaces without `rx_bytes`/`tx_bytes`
  (9 fields) are skipped.
- CPU percentages are relative to the sampling interval (roughly one second);
  short-lived processes can be missed between samples.
- The process table and filter operate on the up to 64 tracked candidates
  (a union of top CPU and top RSS processes), not every process on the
  system. There is no signal sending and no disk I/O or temperature sensors
  yet.
- Memory follows `MemAvailable` when present (falling back to
  free+buffers+cached); cgroup/container limits are not considered.
- History holds 120 samples per graph and is not persisted between runs.
- Sampling runs on the GTK main loop; a very slow `/proc` (for example a
  network-mounted fake root) would make the UI stutter.
- Command lines are read only for the tracked candidates and truncated to
  159 bytes.

## Tests

`make test` builds and runs the core self-tests without a display or GTK:
formatting and UTF-8/JSON helpers, bounded reads and atomic writes, a fake
proc root covering CPU/per-core/per-process deltas, load average, uptime,
memory and swap fallbacks, `/proc/net/dev` non-loopback sums and rates, zero
interval handling, missing-proc failure, report text/JSON, status
path/write/remove, capped process candidates, and mesh parsing with
present/no-pid/dead-pid/malformed nodes. The GUI prefs, themes, sorting and
command-line fallback are verified manually under Xvfb.
