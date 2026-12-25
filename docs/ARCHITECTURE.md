# Orion architecture

Orion (binary and node id `atlas-monitor`) is split into a display-free C99
core under `src/core/` and an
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
  - `proc/<pid>/stat` — every numeric directory is read through a
    size-limited stack buffer using `openat` on the already-open proc
    directory (no per-process malloc/fstat/path formatting) and parsed with a
    `strrchr(')')` split so names with spaces and parentheses keep working. CPU time is `utime + stime`; start time
    (`field 22`) is kept with the pid so a reused pid gets no bogus delta.
    Per-process CPU is `delta_ticks / CLK_TCK / dt * 100`, capped at
    `100 * ncpu`. Names are sanitized (control bytes replaced, invalid UTF-8
    trimmed). Candidates are sorted by CPU then RSS then pid; the output is a
    union of the top 40 CPU candidates and the largest-RSS candidates (up to
    `MON_MAX_PROCS`, 64) so the UI can sort by either metric, while the true
    count is kept in `process_count`. For each returned process
    `/proc/<pid>/cmdline` is read with a bounded raw read via `openat`
    (NULs become spaces, collapsed and sanitized, 159-byte limit) and falls
    back to the process name when empty or unreadable; the display check opens
    `/proc/<pid>/environ` the same way. The per-pid table is replaced only
    after a complete walk; allocation failure keeps the old table.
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
  state, preferences (`Prefs`), theme pointer (`UiTheme`), the process icon
  cache and hover state. Eight built-in themes are hex palettes used both by
  a generated GtkCssProvider and by the Cairo renderer through `parse_hex`:
  Black and White (main canvases, no hue) plus Black/White · Blue/Gold/Rose
  which only tint accents. Canvas/panel/card/border/text colors are identical
  within each Black or White family, so accents never colour the main UI.
  Old config ids (`rose`, `amber`, `aurora`, `ice`, `blue`, `gold`) are mapped
  to a sensible variant when loading `monitor.conf`.
- **Preferences** — loaded at startup from `<config>/atlas-monitor/monitor.conf`
  (`XDG_CONFIG_HOME`, else `~/.config`) with strict value checks, defaults
  applied first; changes are saved with `g_file_set_contents` after
  `g_mkdir_with_parents`. The **Settings** button at the bottom of the
  sidebar pops a GtkPopover (anchored to the button via
  `gtk_popover_set_relative_to`) with refresh rate, theme, per-core
  visibility, and separate header/sidebar transparency sliders (0–80%) and
  blur checkboxes; the timer is restarted on a rate change and the CSS
  provider reloaded plus theme icons retinted on a theme change.
- **Glass (header + sidebar only)** — at startup `monitor_ui_run` checks
  `gdk_screen_is_composited()` and `gdk_screen_get_rgba_visual()`; if both
  exist (and `ATLAS_MONITOR_OPAQUE` is not `1`), the window gets the RGBA
  visual and `app_paintable` (`app->glass`). `apply_theme_css` then makes
  the window background fully transparent, emits translucent colors for the
  header (`prefs.header_transparency`) and sidebar
  (`prefs.sidebar_transparency`) only, and paints the `.mon-content` stack
  with a fully opaque theme background; Cairo cards are always opaque. Without
  a compositor, or with 0% transparency, the window and panels stay opaque.
  `mon_update_blur_region` sets `_KDE_NET_WM_BLUR_BEHIND_REGION` with the
  header and sidebar rectangles (on window resize and preference changes)
  when the matching blur toggle is on; unsupported compositors ignore it.
  Monitor never captures the screen.
- **Layout** — a custom `GtkHeaderBar` (`mon-header`) with a Cairo-drawn
  ATLAS logo, brand label, LIVE/PAUSED pill, a `GtkStack` custom title that
  swaps between the process search entry and a PERFORMANCE pill, and a Pause
  button (no menu/tab strip). A 196 px sidebar holds the two nav buttons
  (`.mon-nav.active`), an activity summary, the ATLAS mesh label, a status
  line and — at the very bottom — a **Settings** button (`.mon-settings`)
  with the gear icon that pops the Preferences popover. Both sidebar and
  header are themable translucent surfaces. A `GtkStack` with slide
  transitions holds the two pages.
- **Icons** — `get_proc_icon` maps process names to icon-theme names (with a
  static alias table for terminals, browsers, editors, ATLAS tools, common
  apps), tries alias → lowercase name → name, and caches the 18 px GdkPixbuf
  (or a sentinel for "no icon") in `app->icon_cache`. Cairo draws it via
  `gdk_cairo_set_source_pixbuf`; processes without an icon get a neutral
  monochrome initial tile. `load_theme_icons` loads tinted symbolic icons for
  the four Performance resource tiles with the theme's text colour and runs
  again whenever the theme changes. The process-name lookup is bounded to
  the 64 tracked processes per sample.
- **Hover** — `proc_area` and `perf_area` listen for motion and leave
  events: rows and group headers show a subtle hover fill, table headers and
  tiles set a pointer cursor, and the selected resource tile gets a hover
  tint. `hover_row`, `hover_col` and `hover_tile` only trigger a redraw when
  they change.
- **Processes page** — `draw_proc_cb` renders a custom-drawn table with a
  40 px header (aggregate CPU %/MEM % big numbers and sortable Name/PID/
  Status/CPU/MEMORY labels), collapsible group rows, 30 px process rows
  (22×22 rounded monogram icon from a name-hash HSL colour, name, PID,
  status dot+word, CPU and memory heat cells with alpha scaled by
  `sqrt(value/max)`), and a drawn scrollbar. Below it a detail line and a
  red *End task* button sit in a GTK row. `proc_press_cb` hit-tests header
  columns, group rows (collapse) and process rows (selection);
  `proc_scroll_cb` handles wheel scrolling; `rebuild_matches` splits tracked
  processes into `is_app` groups, applies the case-folded filter, insertion-
  sorts both groups by the selected key/direction, rebuilds `ProcRow`s,
  keeps selection by PID and computes the heat maxima. `end_task_clicked`
  opens a `GtkMessageDialog`, then `perform_end_task` verifies the target is
  not PID 1/self, checks `/proc/<pid>` ownership against `getuid()` (root
  bypasses), sends `SIGTERM`, reports the result in the detail line and
  schedules a one-off resample 350 ms later.
- **Performance page** — `draw_perf_cb` draws four resource tiles
  (CPU/Memory/Swap/Network) with live sparklines into `app->perf_tiles[]`
  for click hit-testing, then a panel with the resource title, big current
  value, a large smoothed gradient graph (120 samples, network auto-scaled
  to peak), four stat tiles and a detail area: per-core grid (columns wrap
  to width, height fill coloured by load), memory/swap composition bars, or
  network traffic share. `perf_press_cb` selects a clicked tile; arrow keys
  cycle resources.
- **Rendering helpers** — shared Cairo/Pango helpers (`rounded_rect`,
  `draw_text`, `draw_text_ellipsized`, `draw_text_centered`, `text_width`,
  `parse_hex`, `set_color`, `hex_rgba`), smoothed cubic `draw_curve` with
  linear-gradient fill and end dot, `draw_grid`, `draw_stat_tile`,
  `draw_comp_bar`/`draw_split_bar`, `draw_legend`, `draw_pixbuf_centered`
  for icons, and the neutral initial-tile fallback (no hue hashing). Heat
  cells use the theme accent/accent2 with alpha scaled by `sqrt(frac)`;
  state text uses theme-neutral good/accent2/warn values which are grayscale
  in the monochrome themes.
- **Sampling** — `do_sample` calls `mon_sample` once immediately when the
  window opens and then from a `g_timeout_add` timer using
  `prefs.refresh_ms` (new installs default to 2000 ms). The timer callback
  skips sampling and redraws entirely while the window is hidden, unmapped,
  iconified or withdrawn, so a minimized monitor costs no CPU; it resumes on
  the next tick after the window is shown again. Each success pushes
  CPU/memory/swap/network rx/tx into
  fixed 120-sample histories (`memmove` shift), rebuilds process matches,
  updates sidebar/detail/status labels, queues redraws, writes status JSON
  with state `live` or `paused`, and refreshes the mesh line every 5
  samples. A failed sample shows the error without discarding previous
  values.
- **Pausing** — the Pause/Resume toggle sets `app->paused` and updates the
  top-bar pill (`mon-live-paused`); pausing writes `state:"paused"`, keeps
  the data frozen and shows a hint. Resuming writes `live` and samples
  immediately; the next delta spans the paused gap.
- **Filter** — a `GtkSearchEntry` stores a bounded (96-char) needle in
  `App.filter`; `search-changed` rebuilds matches from the cached sample
  without resampling. `stop-search` (Esc) or `clear_filter` empties the
  field, re-renders and returns focus to the active drawing area.
- **Keys** — `key_cb` on the window handles Ctrl+Q (quit), Ctrl+F (focus
  search), Space (pause), F or / (search), S (cycle sort), arrows/
  PageUp/PageDown/Home/End (selection), Delete (End task), Esc (switch page
  or clear filter), q (quit), and on the Performance page arrows switch
  resources. Typing in the search entry passes through untouched.
- **Shutdown** — cancels the timer and any pending resample, removes
  `status.json`, frees the sampler state, the CSS provider and quits the GTK
  loop.

## Tests

`tests/test_core.c` links only the core and builds a fake proc directory:
helper formatting/escaping, bounded reads and atomic writes, first-sample
zeros, second-sample CPU/per-core/per-process/network deltas (with a new pid
and a vanished pid), zero-interval behaviour, missing `MemAvailable`
fallback, missing-root and NULL handling, report text/JSON, status
write/remove, the 64-process candidate cap with RSS ordering, and mesh
parsing for live, no-pid, dead-pid and malformed entries. The UI layer
(preferences persistence, theme variants, icons, hover, sorting, group
collapse, filter, End task dialog, Performance resource switching, Settings
popover) is checked with the built binary under Xvfb. Glass rendering needs
a compositor, which Xvfb does not provide; the opaque fallback is what those
checks exercise.
