#ifndef ATLAS_MONITOR_MONITOR_H
#define ATLAS_MONITOR_MONITOR_H

#include <stdbool.h>
#include <stddef.h>

/* Display-free /proc sampler. Reads CPU, load, memory, swap, network and
 * per-process counters from a proc root (default /proc), computes rates
 * between calls, and returns a small immutable snapshot. */

#define MON_MAX_CPUS 64
/* Track a union of the top CPU and top RSS processes so the UI can sort by
 * either metric and still keep enough candidates for its filter. */
#define MON_MAX_PROCS 64

typedef struct {
    long pid;
    char name[32];
    char cmd[160]; /* sanitized command line, falls back to name */
    double cpu_pct;
    unsigned long long rss_kb;
    char state;
    long tty_nr;  /* controlling terminal, 0 if none */
    bool is_app;  /* has a tty or a DISPLAY/WAYLAND_DISPLAY environment */
} MonProc;

typedef struct {
    double interval; /* seconds since previous sample, 0 on first */
    double cpu_pct;
    int ncpu;
    double per_cpu[MON_MAX_CPUS];
    double load[3];
    double uptime;
    unsigned long long procs;
    unsigned long long running;
    unsigned long long mem_total_kb;
    unsigned long long mem_avail_kb;
    unsigned long long mem_used_kb;
    unsigned long long swap_total_kb;
    unsigned long long swap_free_kb;
    unsigned long long swap_used_kb;
    double mem_pct;
    double swap_pct;
    unsigned long long net_rx_bytes;
    unsigned long long net_tx_bytes;
    double net_rx_rate;
    double net_tx_rate;
    unsigned long long process_count;
    MonProc top[MON_MAX_PROCS];
    int ntop;
} MonSample;

typedef struct {
    bool valid;
    unsigned long long total_ticks;
    unsigned long long idle_ticks;
    unsigned long long per_total[MON_MAX_CPUS];
    unsigned long long per_idle[MON_MAX_CPUS];
    int ncpu;
    unsigned long long net_rx;
    unsigned long long net_tx;
    bool have_net;
    double last_time;

    long *proc_pid;
    unsigned long long *proc_ticks;
    unsigned long long *proc_start;
    size_t nproc;
    size_t cap_proc;
} MonState;

void mon_state_init(MonState *state);
void mon_state_destroy(MonState *state);

/* Samples using CLOCK_MONOTONIC for rate intervals. proc_root may be NULL to
 * use ATLAS_MONITOR_PROC (when set) or /proc. Returns 0 on success. */
int mon_sample(MonState *state, const char *proc_root, MonSample *out,
               char *err, size_t errsz);
/* Explicit-timestamp variant for deterministic tests and replays. */
int mon_sample_at(MonState *state, const char *proc_root, double now_sec,
                  MonSample *out, char *err, size_t errsz);
double mon_now(void);

#endif
