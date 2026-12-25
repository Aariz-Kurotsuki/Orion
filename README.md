# Orion

Orion is the ATLAS system monitor, built in C99 with GTK3, Cairo and Pango.

![Orion 0.5.0 Processes page in the Black · Blue theme: custom ATLAS header bar, sidebar with Settings, icon-bearing process table with heat cells and End task bar](docs/atlas-monitor.png)

![Orion 0.5.0 Performance page: resource tiles with icons and sparklines, large utilization graph, stat tiles and per-core grid](docs/atlas-monitor-performance.png)

![Orion 0.5.0 Processes page in the White · Blue theme](docs/atlas-monitor-white.png)

Orion reads Linux `/proc` directly with its own parser, rate calculator,
per-process CPU accounting, history graphs, JSON writer and status/mesh code.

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
- **Own ATLAS layout** — a custom top bar (logo, Orion brand, live/paused
  pill, centered search or page pill, Pause) and a sidebar with *Processes*,
  *Performance*, live activity, ATLAS mesh and a **Settings** button at the
  bottom. Pages slide between *Processes* and *Performance*.
- **Frosted glass header and sidebar only** — when the desktop has a
  compositing manager and an RGBA visual, the window is RGBA and **only** the
  top bar and the sidebar become translucent, with independent transparency
  (0–80%) and blur toggles in Preferences (default 30% + blur). The process
  and performance content stays fully opaque on its own background, so the
  desktop never shows through the data area. Orion also sets the X11
  `_KDE_NET_WM_BLUR_BEHIND_REGION` hint to those two rectangles for
  compositors that honour it (KWin, Hyprland, picom blur, etc.). Without a
  compositor, or with `ATLAS_MONITOR_OPAQUE=1`, everything stays opaque and
  no blur hint is set.
- **Monochrome main themes with accent fades** — the main canvas is always
  pure black or white: **Black**, **White**, plus **Black · Blue / Gold /
  Rose** and **White · Blue / Gold / Rose**. Accent variants only tint the
  fading details (selection, heat cells, graphs, logo, active nav, big
  numbers), never the canvas or text. No hue is hard-coded elsewhere.
- **Real icons** — process rows look up their icon in the icon theme (with
  hints for terminals, browsers, editors, file managers, ATLAS tools and
  common apps); resource tiles and sidebar buttons use symbolic icons, and
  a calm monochrome initial tile is the fallback when no icon exists. Rows
  and tiles have hover highlights and pointer cursors.
- **Processes page** — aggregated CPU % and memory % in the table header,
  sortable columns (Name, PID, Status, CPU %, Memory), fade-mapped CPU and
  memory heat cells, and collapsible **Apps** / **Background & system**
  groups. Apps are processes attached to a terminal/display (tty or
  `DISPLAY`/`WAYLAND_DISPLAY` in their environment); the rest are background
  and system tasks.
- **End task** — the bottom bar shows the selected process (PID, state, CPU,
  RSS, command line) and an *End task* button. After a confirmation dialog it
  sends `SIGTERM` only to your own processes, never PID 1 or Monitor itself,
  and refuses other users' processes with a message.
- **Performance page** — four resource tiles (CPU, Memory, Swap, Network)
  with live sparklines, a large smoothed history graph (120 samples, network
  auto-scaled), four stat tiles and a detail panel: per-core load grid,
  memory/swap composition bars, or network traffic share. Click a tile or use
  the arrow keys to switch resource.
- **Preferences** — the **Settings** button at the bottom of the sidebar opens
  a popover to change the refresh rate (0.5/1/2/5 s, default 2 s), theme (the eight
  Black/White and Blue/Gold/Rose variants), per-core panel visibility, and
  header/sidebar transparency (0–80%) plus blur behind each panel.
  Preferences are validated and saved to
  `$XDG_CONFIG_HOME/atlas-monitor/monitor.conf` (else
  `~/.config/atlas-monitor/monitor.conf`); sorting choices are saved too.
- **Pause and resume** — Space or the Pause button freezes sampling, keeps the
  last reading on screen, and publishes `state:"paused"`; resume samples
  immediately, averaging rates over the whole paused gap. Hidden, minimized or
  unmapped windows skip sampling and redraws entirely until shown again.
- **Constellation-aware** — publishes a contract-v1 `status.json`, shows
  sibling ATLAS nodes (Terminal, ATEX, AT-Find, Lyra, Quasar) passively from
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
```

Install (binary, desktop entry, icon and menu/icon cache refresh):

```sh
sudo make install                       # system-wide (/usr/local)
make install PREFIX=$HOME/.local        # per-user, no sudo
make install DESTDIR=/tmp/pkg PREFIX=/usr  # staged packaging install
sudo make uninstall                     # remove the installed files
```

`PREFIX` (default `/usr/local`) selects the install root, `BINDIR`/`APPDIR`/
`ICONDIR` can override individual locations, and `DESTDIR` supports staging.
`update-desktop-database` and `gtk-update-icon-cache` run only for real
(non-staged) installs when those tools are available. Uninstall accepts the
same overrides.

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

- **Pages** — click *Processes* or *Performance* in the sidebar. **Esc** on
  the Performance page returns to Processes.
- **Settings** — the button at the bottom of the sidebar opens the
  Preferences popover (refresh rate, theme, per-core panel, header/sidebar
  transparency and blur).
- **Filter processes** — start typing anywhere in the window (or click the
  search field or press **Ctrl+F**) to narrow the table by name, PID or
  command line; **Esc** clears it and returns focus to the window (typing
  while the field is focused edits the filter instead of triggering
  shortcuts).
- **Sort processes** — click a column header to sort by Name, PID, Status,
  CPU % or Memory; click again to reverse.
- **Groups** — click *Apps* or *Background & system* to collapse/expand it;
  counts include the processes currently matching the filter.
- **Select/inspect** — click a row or use **Up/Down/PageUp/PageDown/Home/End**;
  the bottom bar shows PID, state, CPU, RSS and the command line.
- **End task** — click the button or press **Delete** and confirm; Orion
  sends `SIGTERM` to the selected process (own processes only).
- **Performance** — click a resource tile or use the arrow keys; **Space**
  toggles pause from either page.
- **Pause / Resume** button or **Space** freezes and resumes sampling; the
  top-bar pill shows `LIVE` or `PAUSED`.
- **Ctrl+Q** or closing the window quits; **Ctrl+F** jumps to the search
  field.
- The sidebar shows activity figures and the sibling ATLAS constellation
  summary; hover the mesh label for per-node details (path, branch, theme,
  version, indexed files, scan state).

Sampling happens on a GLib timer on the main loop (once per second by
default, configurable in Preferences); the read is small and there is no
worker thread. `focus-in` refreshes the passive mesh
line, and the mesh is read only at startup, on focus, and on pause/resume.

## Integration

Orion is a node in the ATLAS constellation (contract v1) under the node id
`atlas-monitor`. The user-facing name is Orion; the binary, desktop file,
config/cache/state directories and node id remain `atlas-monitor` for
compatibility.

**Publishes:** while the window is open, `<cache>/atlas-monitor/status.json`
is written atomically (`ATLAS_CACHE_DIR`, else `XDG_CACHE_HOME`, else
`~/.cache`):

```json
{"node":"atlas-monitor","contract":1,"version":"0.5.0","present":true,"pid":1234,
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
Lyra (`atlas-edit`) and Quasar (`atlas-disk`) — from the same cache root at startup/focus only.
Dead pids, malformed JSON and wrong node ids fail closed; AT-Find is allowed
to have no pid. Nothing is polled or spawned.

**One-line hooks for other nodes:**

```sh
atlas-monitor --status --json   # {"node":"atlas-monitor","contract":1,...,"present":true|false}
atlas-monitor --mesh --json     # {"node":"atlas-monitor",...,"mesh":{...}}
```

## Limitations in 0.5.0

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
  system. Short-lived or low-CPU/low-memory processes (for example a tiny
  `sleep`) may not appear until they use enough CPU or memory; there is no
  disk I/O or temperature sensor yet.
- *End task* sends only `SIGTERM` after confirmation; there is no "End task
  tree", force-kill button or elevation prompt.
- App vs background grouping is a heuristic based on tty/display environment
  variables, not a desktop app inventory.
- Process icons are matched by name (with built-in aliases) against the
  installed icon theme; unknown processes show a neutral initial tile.
- Backdrop blur is done by the desktop compositor, not by Orion: Orion
  draws translucent header/sidebar pixels and sets the blur-region hint, so
  the actual blur depends on the compositor's blur support. Without a
  compositor the panels stay opaque. The content area is always opaque.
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
path/write/remove, capped process candidates, command-line join/fallback and
environment-based app classification, and mesh parsing with
present/no-pid/dead-pid/malformed nodes. The GUI (pages, filter, sorting,
group collapse, heat cells, real icons, hover, End task confirmation,
Performance tiles, theme variants and preference persistence) is verified
manually under Xvfb.
