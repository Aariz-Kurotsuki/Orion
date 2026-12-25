#include "core/json.h"
#include "core/mesh.h"
#include "core/monitor.h"
#include "core/report.h"
#include "core/status.h"
#include "core/util.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int checks = 0;
static int failures = 0;

static void check(bool ok, const char *what) {
    checks++;
    if (!ok) {
        failures++;
        fprintf(stderr, "FAIL: %s\n", what);
    }
}

static void join(char *out, size_t outsz, const char *a, const char *b) {
    snprintf(out, outsz, "%s/%s", a, b);
}

static bool write_text(const char *path, const char *s) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(s, 1, strlen(s), f) == strlen(s);
    if (fclose(f) != 0) ok = false;
    return ok;
}

static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d))) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                    continue;
                char child[PATH_MAX];
                join(child, sizeof child, path, de->d_name);
                rm_rf(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void test_util(void) {
    char b[64];
    mon_format_bytes(1024, b, sizeof b);
    check(strcmp(b, "1.00 KiB") == 0, "format bytes");
    mon_format_number(1234567, b, sizeof b);
    check(strcmp(b, "1,234,567") == 0, "format number");
    check(mon_utf8_valid("caf\xc3\xa9", 5), "utf8 valid");
    check(!mon_utf8_valid("\x80", 1), "utf8 invalid");
    char out[32];
    check(mon_json_get_field("{\"a\":\"x\\n\"}", "a", out, sizeof out) &&
              strcmp(out, "x\n") == 0,
          "json field");
    check(!mon_json_get_field("{\"a\":\"x\"}junk", "a", out, sizeof out),
          "json rejects trailing garbage");
}

static void test_fileio(const char *base) {
    char dir[PATH_MAX], nested[PATH_MAX], file[PATH_MAX];
    join(dir, sizeof dir, base, "io");
    join(nested, sizeof nested, dir, "a/b");
    check(mon_mkdir_p(nested, 0700) == 0, "mkdir_p");
    join(file, sizeof file, nested, "f");
    check(mon_write_atomic(file, "abc", 3, NULL, 0) == 0, "atomic write");
    char *data = NULL;
    size_t len = 0;
    check(mon_read_small_file(file, 16, &data, &len, NULL, 0) == 0 &&
              len == 3 && data && memcmp(data, "abc", 3) == 0,
          "small file read");
    free(data);
    check(mon_read_small_file(file, 2, &data, &len, NULL, 0) != 0,
          "bounded read rejects large");
    const char raw[] = {'a', '\0', 'b'};
    char nulf[PATH_MAX];
    join(nulf, sizeof nulf, nested, "nul");
    FILE *f = fopen(nulf, "wb");
    if (f) {
        fwrite(raw, 1, sizeof raw, f);
        fclose(f);
    }
    check(mon_read_small_file(nulf, 16, &data, &len, NULL, 0) != 0,
          "bounded read rejects NUL");
}

static void write_proc_stat(const char *dir, const char *comm, char state,
                            unsigned long long utime, unsigned long long stime,
                            unsigned long long start,
                            unsigned long long rss_pages) {
    char path[PATH_MAX], body[1024];
    join(path, sizeof path, dir, "stat");
    snprintf(body, sizeof body,
             "0 (%s) %c 1 100 100 0 -1 4194304 10 0 0 0 %llu %llu 0 0 "
             "20 0 1 0 %llu 1000000 %llu 18446744073709551615 0 0 0 0 0 "
             "0 0 0 0 0 0 0 17 0 0 0 0 0 0\n",
             comm, state, utime, stime, start, rss_pages);
    write_text(path, body);
}

static void make_pid(const char *proc, const char *pid, const char *comm,
                     char state, unsigned long long utime,
                     unsigned long long stime, unsigned long long start,
                     unsigned long long rss_pages) {
    char dir[PATH_MAX];
    join(dir, sizeof dir, proc, pid);
    mon_mkdir_p(dir, 0700);
    write_proc_stat(dir, comm, state, utime, stime, start, rss_pages);
}

static void test_monitor(const char *base) {
    char proc[PATH_MAX];
    join(proc, sizeof proc, base, "proc");
    mon_mkdir_p(proc, 0700);
    char path[PATH_MAX];

    join(path, sizeof path, proc, "stat");
    check(write_text(path, "cpu  100 0 50 850 0 0 0 0\n"
                           "cpu0 60 0 30 510 0 0 0 0\n"
                           "cpu1 40 0 20 340 0 0 0 0\n"
                           "intr 123\n"),
          "write fake stat");
    join(path, sizeof path, proc, "meminfo");
    check(write_text(path, "MemTotal:       16000000 kB\n"
                           "MemFree:         2000000 kB\n"
                           "MemAvailable:    6000000 kB\n"
                           "Buffers:         1000000 kB\n"
                           "Cached:          3000000 kB\n"
                           "SwapTotal:       2000000 kB\n"
                           "SwapFree:        1500000 kB\n"),
          "write fake meminfo");
    join(path, sizeof path, proc, "loadavg");
    check(write_text(path, "0.42 0.35 0.30 1/234 5678\n"),
          "write fake loadavg");
    join(path, sizeof path, proc, "uptime");
    check(write_text(path, "12345.67 999.0\n"), "write fake uptime");
    char netdir[PATH_MAX];
    join(netdir, sizeof netdir, proc, "net");
    mon_mkdir_p(netdir, 0700);
    join(path, sizeof path, proc, "net/dev");
    check(write_text(path,
                     "Inter-|   Receive |  Transmit\n"
                     " face |bytes packets errs drop fifo frame compressed "
                     "multicast|bytes packets errs drop fifo colls carrier "
                     "compressed\n"
                     "    lo: 999999 0 0 0 0 0 0 0 999999 0 0 0 0 0 0 0\n"
                     "  eth0: 1000 0 0 0 0 0 0 0 500 0 0 0 0 0 0 0\n"
                     " wlan0: 2000 0 0 0 0 0 0 0 1500 0 0 0 0 0 0 0\n"),
          "write fake net/dev");
    make_pid(proc, "100", "busy worker", 'R', 10, 5, 500, 250);
    make_pid(proc, "200", "sleeper", 'S', 100, 100, 400, 1000);
    char binpath[PATH_MAX];
    join(binpath, sizeof binpath, proc, "100/cmdline");
    {
        static const char cmdline[] = "busy\0worker\0--fast\0";
        FILE *cf = fopen(binpath, "wb");
        if (cf) {
            fwrite(cmdline, 1, sizeof cmdline - 1, cf);
            fclose(cf);
        }
    }
    join(binpath, sizeof binpath, proc, "100/environ");
    {
        static const char env[] = "PATH=/bin\0DISPLAY=:0\0";
        FILE *ef = fopen(binpath, "wb");
        if (ef) {
            fwrite(env, 1, sizeof env - 1, ef);
            fclose(ef);
        }
    }
    char nonpid[PATH_MAX];
    join(nonpid, sizeof nonpid, proc, "self");
    mon_mkdir_p(nonpid, 0700);

    MonState st;
    mon_state_init(&st);
    MonSample s1;
    char err[256] = "";
    check(mon_sample_at(&st, proc, 100.0, &s1, err, sizeof err) == 0,
          "first sample succeeds");
    check(s1.interval == 0.0 && s1.cpu_pct == 0.0, "first sample no rates");
    check(s1.ncpu == 2 && s1.per_cpu[0] == 0.0 && s1.per_cpu[1] == 0.0,
          "first per-cpu zero");
    check(s1.load[0] == 0.42 && s1.load[1] == 0.35 && s1.load[2] == 0.30,
          "load average parsed");
    check(s1.running == 1, "running processes parsed");
    check(s1.uptime > 12345.6 && s1.uptime < 12345.7, "uptime parsed");
    check(s1.mem_total_kb == 16000000 && s1.mem_avail_kb == 6000000 &&
              s1.mem_used_kb == 10000000,
          "memory totals");
    check(s1.mem_pct > 62.49 && s1.mem_pct < 62.51, "memory percent");
    check(s1.swap_total_kb == 2000000 && s1.swap_free_kb == 1500000 &&
              s1.swap_used_kb == 500000,
          "swap totals");
    check(s1.swap_pct > 24.99 && s1.swap_pct < 25.01, "swap percent");
    check(s1.net_rx_bytes == 3000 && s1.net_tx_bytes == 2000,
          "net bytes exclude loopback");
    check(s1.net_rx_rate == 0.0 && s1.net_tx_rate == 0.0,
          "first net rates zero");
    check(s1.process_count == 2 && s1.procs == 2 && s1.ntop == 2,
          "first process count");
    long pagesz = sysconf(_SC_PAGESIZE);
    unsigned long long rss_kb = 1000ULL * (unsigned long long)(pagesz / 1024);
    check(s1.top[0].rss_kb == rss_kb &&
              s1.top[1].rss_kb == 250ULL * (unsigned long long)(pagesz / 1024),
          "process rss converted");
    check(strcmp(s1.top[1].cmd, "busy worker --fast") == 0,
          "process cmdline joined and sanitized");
    check(strcmp(s1.top[0].cmd, "sleeper") == 0,
          "process cmdline falls back to name");
    check(s1.top[1].is_app && !s1.top[0].is_app,
          "display environment marks app process");

    /* Advance counters by 2 seconds. */
    join(path, sizeof path, proc, "stat");
    check(write_text(path, "cpu  200 0 80 1120 0 0 0 0\n"
                           "cpu0 100 0 40 660 0 0 0 0\n"
                           "cpu1 100 0 40 460 0 0 0 0\n"),
          "rewrite fake stat");
    join(path, sizeof path, proc, "net/dev");
    check(write_text(path,
                     "Inter-|   Receive |  Transmit\n"
                     " face |bytes packets errs drop fifo frame compressed "
                     "multicast|bytes packets errs drop fifo colls carrier "
                     "compressed\n"
                     "    lo: 999999 0 0 0 0 0 0 0 999999 0 0 0 0 0 0 0\n"
                     "  eth0: 3048 0 0 0 0 0 0 0 1524 0 0 0 0 0 0 0\n"
                     " wlan0: 5000 0 0 0 0 0 0 0 3000 0 0 0 0 0 0 0\n"),
          "rewrite fake net/dev");
    make_pid(proc, "100", "busy worker", 'R', 30, 5, 500, 250);
    make_pid(proc, "300", "newproc", 'R', 50, 50, 600, 10);

    MonSample s2;
    check(mon_sample_at(&st, proc, 102.0, &s2, err, sizeof err) == 0,
          "second sample succeeds");
    check(s2.interval > 1.999 && s2.interval < 2.001, "sample interval");
    check(s2.cpu_pct > 32.49 && s2.cpu_pct < 32.51, "cpu percent delta");
    check(s2.per_cpu[0] > 24.99 && s2.per_cpu[0] < 25.01,
          "per-cpu 0 delta");
    check(s2.per_cpu[1] > 39.99 && s2.per_cpu[1] < 40.01,
          "per-cpu 1 delta");
    check(s2.net_rx_rate > 2523.9 && s2.net_rx_rate < 2524.1,
          "net rx rate");
    check(s2.net_tx_rate > 1261.9 && s2.net_tx_rate < 1262.1,
          "net tx rate");
    check(s2.net_rx_bytes == 8048 && s2.net_tx_bytes == 4524,
          "net totals");
    check(s2.process_count == 3 && s2.ntop == 3, "second process count");
    long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) hz = 100;
    double expected_cpu = (20.0 / (double)hz) / 2.0 * 100.0;
    check(s2.ntop == 3 && s2.top[0].pid == 100 &&
              strcmp(s2.top[0].name, "busy worker") == 0,
          "top process identity");
    check(s2.top[0].cpu_pct > expected_cpu - 0.01 &&
              s2.top[0].cpu_pct < expected_cpu + 0.01,
          "top process cpu delta");
    check(s2.top[1].pid == 200 && s2.top[1].cpu_pct == 0.0 &&
              s2.top[2].pid == 300 && s2.top[2].cpu_pct == 0.0,
          "processes sorted by cpu then rss");
    check(s2.top[1].rss_kb == rss_kb, "top process rss");

    /* Same timestamp: zero interval produces zero rates. */
    MonSample s3;
    check(mon_sample_at(&st, proc, 102.0, &s3, err, sizeof err) == 0,
          "zero interval sample");
    check(s3.interval == 0.0 && s3.net_rx_rate == 0.0 &&
              s3.net_tx_rate == 0.0 && s3.cpu_pct == 0.0,
          "zero interval zero rates");
    mon_state_destroy(&st);

    /* Missing MemAvailable falls back to free + buffers + cached. */
    char proc2[PATH_MAX];
    join(proc2, sizeof proc2, base, "proc2");
    mon_mkdir_p(proc2, 0700);
    join(path, sizeof path, proc2, "stat");
    write_text(path, "cpu 10 0 10 80 0 0 0 0\n");
    join(path, sizeof path, proc2, "meminfo");
    write_text(path, "MemTotal: 1000 kB\nMemFree: 100 kB\nBuffers: 50 kB\n"
                     "Cached: 150 kB\n");
    MonState st2;
    mon_state_init(&st2);
    MonSample s4;
    check(mon_sample_at(&st2, proc2, 1.0, &s4, err, sizeof err) == 0,
          "fallback meminfo sample");
    check(s4.mem_avail_kb == 300 && s4.mem_used_kb == 700 &&
              s4.mem_pct > 69.99 && s4.mem_pct < 70.01,
          "fallback memory available");
    check(s4.ntop == 0 && s4.process_count == 0, "no processes in empty proc");
    mon_state_destroy(&st2);

    /* Many processes: the candidate list is capped at MON_MAX_PROCS. */
    char proc3[PATH_MAX];
    join(proc3, sizeof proc3, base, "proc3");
    mon_mkdir_p(proc3, 0700);
    join(path, sizeof path, proc3, "stat");
    write_text(path, "cpu 10 0 10 80 0 0 0 0\n");
    join(path, sizeof path, proc3, "meminfo");
    write_text(path, "MemTotal: 1000 kB\nMemAvailable: 500 kB\n");
    for (int i = 0; i < 70; i++) {
        char pid[16];
        snprintf(pid, sizeof pid, "%d", 1000 + i);
        make_pid(proc3, pid, "worker", 'S', (unsigned long long)i, 0,
                 100 + (unsigned long long)i, 10 + (unsigned long long)i);
    }
    MonState st4;
    mon_state_init(&st4);
    MonSample s5;
    check(mon_sample_at(&st4, proc3, 5.0, &s5, err, sizeof err) == 0,
          "many processes sample");
    check(s5.process_count == 70 && s5.procs == 70, "many processes counted");
    check(s5.ntop == MON_MAX_PROCS, "top processes capped at MON_MAX_PROCS");
    check(s5.top[0].pid == 1069 && s5.top[MON_MAX_PROCS - 1].pid == 1006,
          "capped processes sorted by rss");
    mon_state_destroy(&st4);

    /* Failures. */
    MonState st3;
    mon_state_init(&st3);
    MonSample bad;
    check(mon_sample_at(&st3, "/tmp/atlas-monitor-no-proc-xyz", 1.0, &bad,
                        err, sizeof err) != 0,
          "missing proc root fails");
    check(mon_sample_at(NULL, proc, 1.0, &bad, err, sizeof err) != 0,
          "NULL state fails");
    mon_state_destroy(&st3);
    (void)rss_kb;
}

static void test_report_status_mesh(const char *base) {
    /* Rebuild a tiny proc root and keep the second sample around. */
    char proc[PATH_MAX], path[PATH_MAX];
    join(proc, sizeof proc, base, "proc");
    MonState st;
    mon_state_init(&st);
    MonSample sample;
    char err[256] = "";
    if (mon_sample_at(&st, proc, 100.0, &sample, err, sizeof err) != 0) {
        check(false, "report setup sample");
        mon_state_destroy(&st);
        return;
    }

    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (f) {
        mon_report_text(&sample, f);
        fclose(f);
        check(strstr(buf, "CPU") && strstr(buf, "Memory") &&
                  strstr(buf, "Network") && strstr(buf, "busy worker"),
              "text report content");
        free(buf);
    }
    f = open_memstream(&buf, &len);
    if (f) {
        mon_report_json(&sample, f);
        fclose(f);
        char out[64];
        check(mon_json_get_field(buf, "node", out, sizeof out) &&
                  strcmp(out, "atlas-monitor") == 0,
              "json report node");
        check(mon_json_get_field(buf, "contract", out, sizeof out) &&
                  strcmp(out, "1") == 0,
              "json report contract");
        check(mon_json_get_field(buf, "present", out, sizeof out) &&
                  strcmp(out, "true") == 0,
              "json report present");
        check(mon_json_get_field(buf, "ncpu", out, sizeof out) &&
                  strcmp(out, "2") == 0,
              "json report ncpu");
        check(strstr(buf, "\"top\":[{\"pid\":") != NULL,
              "json report top processes");
        free(buf);
    }
    f = open_memstream(&buf, &len);
    if (f) {
        mon_report_json(NULL, f);
        fclose(f);
        check(strstr(buf, "\"present\":false") != NULL,
              "json report absent");
        free(buf);
    }

    char cache[PATH_MAX], expect[PATH_MAX];
    join(cache, sizeof cache, base, "cache");
    setenv("ATLAS_CACHE_DIR", cache, 1);
    setenv("XDG_CACHE_HOME", cache, 1);
    char *spath = mon_status_path();
    snprintf(expect, sizeof expect, "%s/atlas-monitor/status.json", cache);
    check(spath && strcmp(spath, expect) == 0, "status path");
    free(spath);
    check(mon_status_write(&sample, "live") == 0, "status write");
    char *data = NULL;
    size_t dlen = 0;
    check(mon_read_small_file(expect, 8192, &data, &dlen, NULL, 0) == 0,
          "status file readable");
    if (data) {
        char out[64];
        check(mon_json_get_field(data, "node", out, sizeof out) &&
                  strcmp(out, "atlas-monitor") == 0,
              "status node");
        check(mon_json_get_field(data, "state", out, sizeof out) &&
                  strcmp(out, "live") == 0,
              "status state");
        check(mon_json_get_field(data, "procs", out, sizeof out) &&
                  strcmp(out, "3") == 0,
              "status procs");
        free(data);
    }
    mon_status_remove();
    check(access(expect, F_OK) != 0, "status removed");

    /* Mesh with terminal, atfind and disk sibling files. */
    char d[PATH_MAX], fp[PATH_MAX];
    join(d, sizeof d, cache, "atlas-terminal");
    mon_mkdir_p(d, 0700);
    join(fp, sizeof fp, d, "status.json");
    char body[512];
    snprintf(body, sizeof body,
             "{\"node\":\"atlas-terminal\",\"contract\":1,\"version\":\"0.4.0\","
             "\"present\":true,\"pid\":%ld,\"cwd\":\"/home/tester/src\","
             "\"theme\":\"nord\",\"branch\":\"main\"}\n",
             (long)getpid());
    check(write_text(fp, body), "mesh terminal status");
    join(d, sizeof d, cache, "atfind");
    mon_mkdir_p(d, 0700);
    join(fp, sizeof fp, d, "status.json");
    check(write_text(fp, "{\"node\":\"atfind\",\"present\":true,"
                         "\"entries\":4200,\"root\":\"/home/tester\"}\n"),
          "mesh atfind status");
    join(d, sizeof d, cache, "atlas-disk");
    mon_mkdir_p(d, 0700);
    join(fp, sizeof fp, d, "status.json");
    snprintf(body, sizeof body,
             "{\"node\":\"atlas-disk\",\"contract\":1,\"present\":true,"
             "\"pid\":%ld,\"version\":\"0.2.0\",\"root\":\"/home/tester/Downloads\","
             "\"state\":\"idle\",\"disk\":123456}\n",
             (long)getpid());
    check(write_text(fp, body), "mesh disk status");
    join(d, sizeof d, cache, "atlas-edit");
    mon_mkdir_p(d, 0700);
    join(fp, sizeof fp, d, "status.json");
    check(write_text(fp, "{\"node\":\"atlas-edit\",\"present\":true,"
                         "\"pid\":99999999,\"path\":\"/tmp/x.c\"}\n"),
          "mesh dead edit status");
    join(d, sizeof d, cache, "atex");
    mon_mkdir_p(d, 0700);
    join(fp, sizeof fp, d, "status.json");
    check(write_text(fp, "{\"node\":\"atex\",\"present\":true} junk"),
          "mesh malformed atex");

    MonMesh mesh;
    mon_mesh_load(&mesh);
    check(mesh.node[MON_MESH_TERMINAL].present, "mesh terminal present");
    check(mesh.node[MON_MESH_ATFIND].present, "mesh atfind present");
    check(mesh.node[MON_MESH_DISK].present, "mesh disk present");
    check(mesh.node[MON_MESH_DISK].disk == 123456, "mesh disk size");
    check(!mesh.node[MON_MESH_EDIT].present, "mesh dead pid absent");
    check(!mesh.node[MON_MESH_ATEX].present, "mesh malformed absent");
    char *summary = mon_mesh_summary(&mesh);
    check(summary && strstr(summary, "Terminal src") &&
              strstr(summary, "Quasar Downloads (idle)"),
          "mesh summary");
    free(summary);
    char *details = mon_mesh_details(&mesh);
    check(details && strstr(details, "Quasar — ") &&
              strstr(details, "AT-Find — 4200 files"),
          "mesh details");
    free(details);
    char *json = mon_mesh_json(&mesh);
    check(json && strstr(json, "\"node\":\"atlas-monitor\"") &&
              strstr(json, "\"atlas-disk\":{\"present\":true") &&
              strstr(json, "\"atex\":{\"present\":false}"),
          "mesh json");
    if (json) {
        char out[64];
        check(mon_json_get_field(json, "contract", out, sizeof out) &&
                  strcmp(out, "1") == 0,
              "mesh json contract");
        free(json);
    }
    mon_state_destroy(&st);
    (void)path;
}

int main(void) {
    char tmpl[] = "/tmp/atlas-monitor-test-XXXXXX";
    char *base = mkdtemp(tmpl);
    if (!base) {
        fprintf(stderr, "could not create temp dir: %s\n", strerror(errno));
        return 1;
    }
    test_util();
    test_fileio(base);
    test_monitor(base);
    test_report_status_mesh(base);
    rm_rf(base);
    printf("atlas-monitor core tests: %d checks, %d failures\n", checks,
           failures);
    return failures ? 1 : 0;
}
