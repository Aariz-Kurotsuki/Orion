#include "core/monitor.h"

#include "core/util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static unsigned long long sadd(unsigned long long a, unsigned long long b) {
    if (ULLONG_MAX - a < b) return ULLONG_MAX;
    return a + b;
}

void mon_state_init(MonState *s) {
    if (!s) return;
    memset(s, 0, sizeof *s);
    s->last_time = -1.0;
}

void mon_state_destroy(MonState *s) {
    if (!s) return;
    free(s->proc_pid);
    free(s->proc_ticks);
    free(s->proc_start);
    memset(s, 0, sizeof *s);
    s->last_time = -1.0;
}

double mon_now(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool read_proc_file(const char *root, const char *rel, size_t max,
                           char **out, char *err, size_t errsz) {
    char path[PATH_MAX];
    if (!root || !root[0]) root = "/proc";
    int n = snprintf(path, sizeof path, "%s/%s", root, rel);
    if (n < 0 || (size_t)n >= sizeof path) {
        if (err && errsz) snprintf(err, errsz, "path too long");
        return false;
    }
    return mon_read_small_file(path, max, out, NULL, err, errsz) == 0;
}

/* Reads /proc/<pid>/stat straight into a caller buffer using openat on the
 * already-open proc directory. Avoids per-process malloc/fstat overhead. */
static bool read_proc_stat_at(int rootfd, long pid, char *buf, size_t cap) {
    if (!buf || cap < 2) return false;
    char rel[64];
    int n = snprintf(rel, sizeof rel, "%ld/stat", pid);
    if (n < 0 || (size_t)n >= sizeof rel) return false;
    int fd;
    do {
        fd = openat(rootfd, rel, O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return false;
    size_t len = 0;
    while (len + 1 < cap) {
        ssize_t got = read(fd, buf + len, cap - 1 - len);
        if (got < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (got == 0) break;
        len += (size_t)got;
    }
    close(fd);
    if (len == 0) return false;
    buf[len] = '\0';
    return true;
}

static bool parse_cpu_line(const char *line, unsigned long long *total,
                           unsigned long long *idle, int *core_idx) {
    if (strncmp(line, "cpu", 3) != 0) return false;
    const char *p = line + 3;
    int idx = -1;
    if (*p >= '0' && *p <= '9') {
        char *end = NULL;
        long v = strtol(p, &end, 10);
        if (!end || end == p || v < 0) return false;
        idx = (int)v;
        p = end;
    } else if (*p != ' ' && *p != '\t') {
        return false;
    }
    unsigned long long vals[8] = {0};
    int n = 0;
    while (n < 8 && *p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        char *end = NULL;
        errno = 0;
        unsigned long long v = strtoull(p, &end, 10);
        if (end == p || errno == ERANGE) break;
        vals[n++] = v;
        p = end;
    }
    if (n < 4) return false;
    unsigned long long sum = 0;
    for (int i = 0; i < n; i++) sum = sadd(sum, vals[i]);
    *total = sum;
    *idle = sadd(vals[3], vals[4]);
    if (core_idx) *core_idx = idx;
    return true;
}

static void parse_loadavg(const char *buf, MonSample *out) {
    unsigned long long running = 0, total = 0;
    int n = sscanf(buf, "%lf %lf %lf %llu/%llu", &out->load[0],
                   &out->load[1], &out->load[2], &running, &total);
    if (n >= 4) out->running = running;
    (void)total;
}

static void parse_meminfo(const char *buf, MonSample *out) {
    unsigned long long total = 0, avail = 0, free_kb = 0, buffers = 0,
                       cached = 0, swap_total = 0, swap_free = 0;
    bool have_avail = false;
    const char *p = buf;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[160];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        char key[32] = "";
        unsigned long long val = 0;
        if (sscanf(line, "%31s %llu", key, &val) == 2) {
            if (strcmp(key, "MemTotal:") == 0)
                total = val;
            else if (strcmp(key, "MemAvailable:") == 0) {
                avail = val;
                have_avail = true;
            } else if (strcmp(key, "MemFree:") == 0)
                free_kb = val;
            else if (strcmp(key, "Buffers:") == 0)
                buffers = val;
            else if (strcmp(key, "Cached:") == 0)
                cached = val;
            else if (strcmp(key, "SwapTotal:") == 0)
                swap_total = val;
            else if (strcmp(key, "SwapFree:") == 0)
                swap_free = val;
        }
        p = nl ? nl + 1 : NULL;
    }
    if (!have_avail) avail = sadd(sadd(free_kb, buffers), cached);
    if (avail > total) avail = total;
    if (swap_free > swap_total) swap_free = swap_total;
    out->mem_total_kb = total;
    out->mem_avail_kb = avail;
    out->mem_used_kb = total > avail ? total - avail : 0;
    out->mem_pct = total > 0 ? 100.0 * (double)out->mem_used_kb / (double)total
                             : 0.0;
    out->swap_total_kb = swap_total;
    out->swap_free_kb = swap_free;
    out->swap_used_kb = swap_total - swap_free;
    out->swap_pct = swap_total > 0
                        ? 100.0 * (double)out->swap_used_kb / (double)swap_total
                        : 0.0;
}

static void parse_netdev(const char *buf, MonSample *out) {
    unsigned long long rx = 0, tx = 0;
    const char *p = buf;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[512];
        if (len >= sizeof line) len = sizeof line - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        char *colon = strchr(line, ':');
        if (colon) {
            *colon = '\0';
            char *name = line;
            while (*name == ' ' || *name == '\t') name++;
            char *end = name + strlen(name);
            while (end > name && (end[-1] == ' ' || end[-1] == '\t')) end--;
            *end = '\0';
            if (strcmp(name, "lo") != 0) {
                char *q = colon + 1;
                unsigned long long vals[16];
                int n = 0;
                while (n < 16) {
                    while (*q == ' ' || *q == '\t') q++;
                    if (!*q) break;
                    char *e = NULL;
                    errno = 0;
                    unsigned long long v = strtoull(q, &e, 10);
                    if (e == q || errno == ERANGE) break;
                    vals[n++] = v;
                    q = e;
                }
                if (n >= 9) {
                    rx = sadd(rx, vals[0]);
                    tx = sadd(tx, vals[8]);
                }
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    out->net_rx_bytes = rx;
    out->net_tx_bytes = tx;
}

static void sanitize_copy(char *dst, size_t dstsz, const char *src,
                          size_t len) {
    if (!dst || dstsz == 0) return;
    size_t o = 0;
    for (size_t i = 0; i < len && o + 1 < dstsz; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[o++] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
    }
    dst[o] = '\0';
    while (o > 0 && !mon_utf8_valid(dst, o)) dst[--o] = '\0';
}

static bool parse_proc_stat(const char *buf, char *name, size_t namesz,
                           char *state, unsigned long long *ticks,
                           unsigned long long *start, unsigned long long *rss,
                           long *tty_nr) {
    const char *lparen = strchr(buf, '(');
    const char *rparen = strrchr(buf, ')');
    if (!lparen || !rparen || rparen < lparen) return false;
    sanitize_copy(name, namesz, lparen + 1, (size_t)(rparen - lparen - 1));
    if (!name[0]) snprintf(name, namesz, "?");
    const char *p = rparen + 1;
    while (*p == ' ') p++;
    char st = *p ? *p : '?';
    if (*p) p++;
    char rest[1024];
    size_t rl = strlen(p);
    if (rl >= sizeof rest) rl = sizeof rest - 1;
    memcpy(rest, p, rl);
    rest[rl] = '\0';
    unsigned long long utime = 0, stime = 0, stt = 0, rss_pages = 0;
    bool has_utime = false, has_stime = false, has_start = false,
         has_rss = false;
    char *save = NULL;
    int idx = 0;
    long tty = 0;
    for (char *tok = strtok_r(rest, " \t\n", &save); tok;
         tok = strtok_r(NULL, " \t\n", &save), idx++) {
        if (idx == 3) {
            tty = strtol(tok, NULL, 10);
        } else if (idx == 10) {
            utime = strtoull(tok, NULL, 10);
            has_utime = true;
        } else if (idx == 11) {
            stime = strtoull(tok, NULL, 10);
            has_stime = true;
        } else if (idx == 18) {
            stt = strtoull(tok, NULL, 10);
            has_start = true;
        } else if (idx == 20) {
            rss_pages = strtoull(tok, NULL, 10);
            has_rss = true;
        }
        if (idx > 20) break;
    }
    if (!has_utime || !has_stime || !has_start || !has_rss) return false;
    *state = st;
    *ticks = utime + stime;
    *start = stt;
    *rss = rss_pages;
    if (tty_nr) *tty_nr = tty;
    return true;
}

typedef struct {
    long pid;
    char name[32];
    double cpu_pct;
    unsigned long long rss_kb;
    char state;
    long tty_nr;
    unsigned long long ticks;
    unsigned long long start;
} ProcCand;

static int cand_cmp(const void *a, const void *b) {
    const ProcCand *pa = a;
    const ProcCand *pb = b;
    if (pa->cpu_pct != pb->cpu_pct) return pa->cpu_pct > pb->cpu_pct ? -1 : 1;
    if (pa->rss_kb != pb->rss_kb) return pa->rss_kb > pb->rss_kb ? -1 : 1;
    if (pa->pid != pb->pid) return pa->pid < pb->pid ? -1 : 1;
    return 0;
}

static int cand_cmp_rss(const void *a, const void *b) {
    const ProcCand *pa = a;
    const ProcCand *pb = b;
    if (pa->rss_kb != pb->rss_kb) return pa->rss_kb > pb->rss_kb ? -1 : 1;
    if (pa->cpu_pct != pb->cpu_pct) return pa->cpu_pct > pb->cpu_pct ? -1 : 1;
    if (pa->pid != pb->pid) return pa->pid < pb->pid ? -1 : 1;
    return 0;
}

/* Checks a bounded slice of /proc/<pid>/environ for a graphical session. */
static bool proc_has_display(int rootfd, long pid) {
    char rel[64];
    int n = snprintf(rel, sizeof rel, "%ld/environ", pid);
    if (n < 0 || (size_t)n >= sizeof rel) return false;
    int fd = openat(rootfd, rel, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[4096];
    ssize_t got = read(fd, buf, sizeof buf);
    close(fd);
    if (got <= 0) return false;
    ssize_t i = 0;
    while (i < got) {
        size_t remain = (size_t)(got - i);
        size_t len = 0;
        while (len < remain && buf[i + len] != '\0') len++;
        if ((len > 8 && strncmp(buf + i, "DISPLAY=", 8) == 0) ||
            (len > 16 && strncmp(buf + i, "WAYLAND_DISPLAY=", 16) == 0))
            return true;
        i += (ssize_t)len + 1;
    }
    return false;
}

/* Reads /proc/<pid>/cmdline (NUL-separated) into a display string. */
static void read_proc_cmd(int rootfd, long pid, const char *fallback,
                          char *out, size_t outsz) {
    if (!out || outsz == 0) return;
    out[0] = '\0';
    char rel[64];
    int n = snprintf(rel, sizeof rel, "%ld/cmdline", pid);
    if (n < 0 || (size_t)n >= sizeof rel) return;
    int fd = openat(rootfd, rel, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (fallback) {
            size_t flen = strlen(fallback);
            if (flen >= outsz) flen = outsz - 1;
            memcpy(out, fallback, flen);
            out[flen] = '\0';
        }
        return;
    }
    char buf[512];
    ssize_t got = 0;
    while (got < (ssize_t)sizeof buf) {
        ssize_t r = read(fd, buf + got, sizeof buf - (size_t)got);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        got += r;
    }
    close(fd);
    if (got <= 0) return;
    for (ssize_t i = 0; i < got; i++)
        if (buf[i] == '\0') buf[i] = ' ';
    while (got > 0 && (buf[got - 1] == ' ' || buf[got - 1] == '\n')) got--;
    char clean[160];
    sanitize_copy(clean, sizeof clean, buf, (size_t)got);
    /* Collapse repeated spaces produced by trailing NUL padding. */
    size_t w = 0;
    bool prev_space = false;
    for (size_t i = 0; clean[i] && w + 1 < outsz; i++) {
        char c = clean[i];
        if (c == ' ') {
            if (prev_space) continue;
            prev_space = true;
        } else {
            prev_space = false;
        }
        out[w++] = c;
    }
    out[w] = '\0';
    if (!out[0] && fallback) {
        size_t flen = strlen(fallback);
        if (flen >= outsz) flen = outsz - 1;
        memcpy(out, fallback, flen);
        out[flen] = '\0';
    }
}

static bool all_digits(const char *s) {
    if (!s || !s[0]) return false;
    for (const char *p = s; *p; p++)
        if (*p < '0' || *p > '9') return false;
    return true;
}

static void scan_processes(const char *root, MonState *state, double dt,
                           MonSample *out) {
    char dirpath[PATH_MAX];
    snprintf(dirpath, sizeof dirpath, "%s", root);
    DIR *dir = opendir(dirpath);
    if (!dir) {
        out->ntop = 0;
        return;
    }
    int rootfd = dirfd(dir);
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) hz = 100;
    long pagesz = sysconf(_SC_PAGESIZE);
    if (pagesz <= 0) pagesz = 4096;

    ProcCand *cands = NULL;
    size_t ncand = 0, cap_cand = 0;
    long *new_pid = NULL;
    unsigned long long *new_ticks = NULL, *new_start = NULL;
    size_t nnew = 0, cap_new = 0;
    bool oom = false;

    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (!all_digits(de->d_name)) continue;
        char *end = NULL;
        errno = 0;
        long pid = strtol(de->d_name, &end, 10);
        if (errno || !end || *end || pid <= 0) continue;
        char data[4096];
        if (rootfd < 0 || !read_proc_stat_at(rootfd, pid, data, sizeof data))
            continue;
        char name[32] = "";
        char st = '?';
        unsigned long long ticks = 0, start = 0, rss_pages = 0;
        long tty_nr = 0;
        bool ok = parse_proc_stat(data, name, sizeof name, &st, &ticks,
                                  &start, &rss_pages, &tty_nr);
        if (!ok) continue;

        unsigned long long prev_ticks = 0, prev_start = 0;
        bool found_prev = false;
        for (size_t i = 0; i < state->nproc; i++) {
            if (state->proc_pid[i] == pid) {
                prev_ticks = state->proc_ticks[i];
                prev_start = state->proc_start[i];
                found_prev = true;
                break;
            }
        }
        double cpu = 0.0;
        if (state->valid && found_prev && prev_start == start &&
            ticks >= prev_ticks && dt > 0.0) {
            unsigned long long delta = ticks - prev_ticks;
            cpu = (double)delta / (double)hz / dt * 100.0;
            if (cpu < 0.0) cpu = 0.0;
            double cap = 100.0 * (state->ncpu > 0 ? state->ncpu : 1);
            if (cpu > cap) cpu = cap;
        }
        unsigned long long rss_pages_s = rss_pages;
        unsigned long long rss_kb =
            rss_pages_s * (unsigned long long)(pagesz / 1024);

        if (ncand == cap_cand) {
            size_t ncap = cap_cand ? cap_cand * 2 : 256;
            ProcCand *nn = realloc(cands, ncap * sizeof *nn);
            if (!nn) {
                oom = true;
                break;
            }
            cands = nn;
            cap_cand = ncap;
        }
        cands[ncand].pid = pid;
        memcpy(cands[ncand].name, name, sizeof name);
        cands[ncand].cpu_pct = cpu;
        cands[ncand].rss_kb = rss_kb;
        cands[ncand].state = st;
        cands[ncand].tty_nr = tty_nr;
        cands[ncand].ticks = ticks;
        cands[ncand].start = start;
        ncand++;

        if (nnew == cap_new) {
            size_t ncap = cap_new ? cap_new * 2 : 256;
            long *np = realloc(new_pid, ncap * sizeof *np);
            unsigned long long *nt = realloc(new_ticks, ncap * sizeof *nt);
            unsigned long long *ns = realloc(new_start, ncap * sizeof *ns);
            if (np) new_pid = np;
            if (nt) new_ticks = nt;
            if (ns) new_start = ns;
            if (!np || !nt || !ns) {
                oom = true;
                break;
            }
            cap_new = ncap;
        }
        new_pid[nnew] = pid;
        new_ticks[nnew] = ticks;
        new_start[nnew] = start;
        nnew++;
    }
    out->process_count = ncand;
    out->procs = ncand;
    if (ncand > 1) qsort(cands, ncand, sizeof *cands, cand_cmp);
    /* Select a union of top CPU and top RSS processes so the UI can sort by
     * either metric without losing candidates. The result is in CPU order. */
    size_t picked = ncand < 40 ? ncand : 40;
    if (picked < MON_MAX_PROCS && ncand > picked) {
        ProcCand *by_rss = malloc(ncand * sizeof *by_rss);
        if (by_rss) {
            memcpy(by_rss, cands, ncand * sizeof *by_rss);
            qsort(by_rss, ncand, sizeof *by_rss, cand_cmp_rss);
            for (size_t i = 0; i < ncand && picked < MON_MAX_PROCS; i++) {
                bool dup = false;
                for (size_t k = 0; k < picked; k++) {
                    if (cands[k].pid == by_rss[i].pid) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                cands[picked++] = by_rss[i];
            }
            free(by_rss);
        }
    }
    if (picked > 1) qsort(cands, picked, sizeof *cands, cand_cmp);
    out->ntop = 0;
    for (size_t i = 0; i < picked && out->ntop < MON_MAX_PROCS; i++) {
        MonProc *mp = &out->top[out->ntop++];
        mp->pid = cands[i].pid;
        memcpy(mp->name, cands[i].name, sizeof mp->name);
        mp->cpu_pct = cands[i].cpu_pct;
        mp->rss_kb = cands[i].rss_kb;
        mp->state = cands[i].state;
        mp->tty_nr = cands[i].tty_nr;
        read_proc_cmd(rootfd, mp->pid, mp->name, mp->cmd, sizeof mp->cmd);
        mp->is_app = cands[i].tty_nr != 0 || proc_has_display(rootfd, mp->pid);
    }
    closedir(dir);
    free(cands);
    if (!oom) {
        free(state->proc_pid);
        free(state->proc_ticks);
        free(state->proc_start);
        state->proc_pid = new_pid;
        state->proc_ticks = new_ticks;
        state->proc_start = new_start;
        state->nproc = nnew;
        state->cap_proc = cap_new;
    } else {
        free(new_pid);
        free(new_ticks);
        free(new_start);
    }
}

int mon_sample_at(MonState *state, const char *proc_root, double now_sec,
                  MonSample *out, char *err, size_t errsz) {
    if (err && errsz) err[0] = '\0';
    if (!state || !out) {
        if (err && errsz) snprintf(err, errsz, "invalid arguments");
        return -1;
    }
    memset(out, 0, sizeof *out);
    if (!proc_root || !proc_root[0]) {
        const char *env = getenv("ATLAS_MONITOR_PROC");
        proc_root = env && env[0] ? env : "/proc";
    }
    double dt = 0.0;
    if (state->valid && state->last_time >= 0.0 && now_sec > state->last_time)
        dt = now_sec - state->last_time;
    out->interval = dt;

    char *stat_buf = NULL;
    if (!read_proc_file(proc_root, "stat", 256 * 1024, &stat_buf, err, errsz)) {
        return -1;
    }
    unsigned long long cur_total = 0, cur_idle = 0;
    bool have_total = false;
    unsigned long long core_total[MON_MAX_CPUS] = {0};
    unsigned long long core_idle[MON_MAX_CPUS] = {0};
    bool core_seen[MON_MAX_CPUS] = {0};
    int max_core = -1;
    char *line = stat_buf;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        unsigned long long total = 0, idle = 0;
        int idx = -1;
        if (parse_cpu_line(line, &total, &idle, &idx)) {
            if (idx < 0) {
                cur_total = total;
                cur_idle = idle;
                have_total = true;
            } else if (idx < MON_MAX_CPUS) {
                core_total[idx] = total;
                core_idle[idx] = idle;
                core_seen[idx] = true;
                if (idx > max_core) max_core = idx;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(stat_buf);
    if (!have_total) {
        if (err && errsz) snprintf(err, errsz, "no cpu line in stat");
        return -1;
    }
    char *mem_buf = NULL;
    if (!read_proc_file(proc_root, "meminfo", 64 * 1024, &mem_buf, err,
                        errsz)) {
        return -1;
    }
    parse_meminfo(mem_buf, out);
    free(mem_buf);
    if (state->valid && cur_total >= state->total_ticks) {
        unsigned long long dt_total = cur_total - state->total_ticks;
        unsigned long long dt_idle =
            cur_idle >= state->idle_ticks ? cur_idle - state->idle_ticks : 0;
        if (dt_total > 0) {
            double busy = (double)(dt_total - (dt_idle <= dt_total ? dt_idle : dt_total));
            out->cpu_pct = 100.0 * busy / (double)dt_total;
        }
    } else {
        out->cpu_pct = 0.0;
    }
    int ncpu = max_core + 1;
    if (ncpu > MON_MAX_CPUS) ncpu = MON_MAX_CPUS;
    out->ncpu = max_core >= 0 ? ncpu : 0;
    for (int i = 0; i < out->ncpu; i++) {
        if (!core_seen[i]) {
            out->per_cpu[i] = 0.0;
            continue;
        }
        if (state->valid && i < state->ncpu &&
            core_total[i] >= state->per_total[i]) {
            unsigned long long dt_total = core_total[i] - state->per_total[i];
            unsigned long long dt_idle = core_idle[i] >= state->per_idle[i]
                                             ? core_idle[i] - state->per_idle[i]
                                             : 0;
            if (dt_total > 0) {
                double busy = (double)(dt_total - (dt_idle <= dt_total ? dt_idle : dt_total));
                out->per_cpu[i] = 100.0 * busy / (double)dt_total;
            }
        }
        state->per_total[i] = core_total[i];
        state->per_idle[i] = core_idle[i];
    }
    state->total_ticks = cur_total;
    state->idle_ticks = cur_idle;
    state->ncpu = out->ncpu;

    /* Optional files: missing ones leave zeros instead of failing. */
    char *buf = NULL;
    if (read_proc_file(proc_root, "loadavg", 4096, &buf, NULL, 0)) {
        parse_loadavg(buf, out);
        free(buf);
    }
    if (read_proc_file(proc_root, "uptime", 4096, &buf, NULL, 0)) {
        sscanf(buf, "%lf", &out->uptime);
        free(buf);
    }
    if (read_proc_file(proc_root, "net/dev", 128 * 1024, &buf, NULL, 0)) {
        parse_netdev(buf, out);
        free(buf);
    }
    if (state->valid && state->have_net && dt > 0.0) {
        if (out->net_rx_bytes >= state->net_rx)
            out->net_rx_rate =
                (double)(out->net_rx_bytes - state->net_rx) / dt;
        if (out->net_tx_bytes >= state->net_tx)
            out->net_tx_rate =
                (double)(out->net_tx_bytes - state->net_tx) / dt;
    }
    state->net_rx = out->net_rx_bytes;
    state->net_tx = out->net_tx_bytes;
    state->have_net = true;

    scan_processes(proc_root, state, dt, out);

    state->valid = true;
    state->last_time = now_sec;
    return 0;
}

int mon_sample(MonState *state, const char *proc_root, MonSample *out,
               char *err, size_t errsz) {
    return mon_sample_at(state, proc_root, mon_now(), out, err, errsz);
}
