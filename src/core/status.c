#include "core/status.h"

#include "core/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef MON_VERSION
#define MON_VERSION "0.5.0"
#endif

static char *dup_str(const char *s) {
    if (!s) return NULL;
    char *p = malloc(strlen(s) + 1);
    if (!p) return NULL;
    strcpy(p, s);
    return p;
}

static char *join_path(const char *a, const char *b) {
    if (!a || !b) return NULL;
    size_t la = strlen(a), lb = strlen(b);
    bool slash = la > 0 && a[la - 1] != '/';
    char *p = malloc(la + (slash ? 1 : 0) + lb + 1);
    if (!p) return NULL;
    memcpy(p, a, la);
    size_t pos = la;
    if (slash) p[pos++] = '/';
    memcpy(p + pos, b, lb);
    p[pos + lb] = '\0';
    return p;
}

static char *cache_root(void) {
    const char *v = getenv("ATLAS_CACHE_DIR");
    if (v && v[0]) return dup_str(v);
    v = getenv("XDG_CACHE_HOME");
    if (v && v[0]) return dup_str(v);
    const char *home = getenv("HOME");
    if (!home || !home[0]) return NULL;
    return join_path(home, ".cache");
}

char *mon_status_path(void) {
    char *root = cache_root();
    if (!root) return NULL;
    char *dir = join_path(root, "atlas-monitor");
    free(root);
    if (!dir) return NULL;
    char *path = join_path(dir, "status.json");
    free(dir);
    return path;
}

int mon_status_write(const MonSample *sample, const char *state) {
    if (!sample) return -1;
    char *path = mon_status_path();
    if (!path) return -1;
    char *dir = dup_str(path);
    if (!dir) {
        free(path);
        return -1;
    }
    char *slash = strrchr(dir, '/');
    if (slash) *slash = '\0';
    if (slash && mon_mkdir_p(dir, 0700) != 0) {
        free(dir);
        free(path);
        return -1;
    }
    free(dir);
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f) {
        free(path);
        return -1;
    }
    fputs("{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\""
          MON_VERSION "\",\"present\":true,\"pid\":",
          f);
    fprintf(f, "%ld", (long)getpid());
    fputs(",\"updated\":", f);
    fprintf(f, "%ld", (long)time(NULL));
    fputs(",\"state\":", f);
    mon_json_string(f, state ? state : "live");
    fprintf(f,
            ",\"cpu\":%.2f,\"ncpu\":%d,\"mem_pct\":%.2f,"
            "\"mem_used_kb\":%llu,\"mem_total_kb\":%llu,"
            "\"swap_pct\":%.2f,\"load\":%.2f,\"load1\":%.2f,\"load2\":%.2f,"
            "\"procs\":%llu,\"running\":%llu,\"uptime\":%.2f,"
            "\"net_rx_rate\":%.2f,\"net_tx_rate\":%.2f}\n",
            sample->cpu_pct, sample->ncpu, sample->mem_pct,
            sample->mem_used_kb, sample->mem_total_kb, sample->swap_pct,
            sample->load[0], sample->load[1], sample->load[2], sample->procs,
            sample->running, sample->uptime, sample->net_rx_rate,
            sample->net_tx_rate);
    if (fclose(f) != 0) {
        free(buf);
        free(path);
        return -1;
    }
    int rc = mon_write_atomic_nosync(path, buf, len, NULL, 0);
    free(buf);
    free(path);
    return rc;
}

void mon_status_remove(void) {
    char *path = mon_status_path();
    if (!path) return;
    unlink(path);
    free(path);
}

int mon_status_print_json(void) {
    char *path = mon_status_path();
    if (!path) {
        fputs("{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\""
              MON_VERSION "\",\"present\":false}\n",
              stdout);
        return 0;
    }
    char *data = NULL;
    size_t len = 0;
    if (mon_read_small_file(path, 64 * 1024, &data, &len, NULL, 0) == 0) {
        fwrite(data, 1, len, stdout);
        if (len == 0 || data[len - 1] != '\n') fputc('\n', stdout);
        free(data);
        free(path);
        return 0;
    }
    free(path);
    fputs("{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\""
          MON_VERSION "\",\"present\":false}\n",
          stdout);
    return 0;
}
