#include "core/mesh.h"

#include "core/json.h"
#include "core/util.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MON_VERSION
#define MON_VERSION "0.2.0"
#endif

#define MON_MESH_STATUS_MAX (64 * 1024)
#define MON_MESH_PATH_MAX 1024

static const char *const node_ids[MON_MESH_COUNT] = {
    "atlas-terminal", "atex", "atfind", "atlas-edit", "atlas-disk"};
static const char *const node_labels[MON_MESH_COUNT] = {
    "Terminal", "ATEX", "AT-Find", "Edit", "Disk"};

const char *mon_mesh_node_id(MonMeshKind kind) {
    if (kind < 0 || kind >= MON_MESH_COUNT) return "";
    return node_ids[kind];
}

const char *mon_mesh_node_label(MonMeshKind kind) {
    if (kind < 0 || kind >= MON_MESH_COUNT) return "";
    return node_labels[kind];
}

char *mon_mesh_cache_root(void) {
    const char *v = getenv("ATLAS_CACHE_DIR");
    if (v && v[0]) {
        char *p = malloc(strlen(v) + 1);
        if (!p) return NULL;
        strcpy(p, v);
        return p;
    }
    v = getenv("XDG_CACHE_HOME");
    if (v && v[0]) {
        char *p = malloc(strlen(v) + 1);
        if (!p) return NULL;
        strcpy(p, v);
        return p;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) return NULL;
    size_t n = strlen(home);
    char *p = malloc(n + 8);
    if (!p) return NULL;
    memcpy(p, home, n);
    memcpy(p + n, "/.cache", 8);
    return p;
}

static bool parse_long(const char *tok, long *out) {
    if (!tok || !tok[0]) return false;
    char *end = NULL;
    errno = 0;
    long v = strtol(tok, &end, 10);
    if (errno || !end || *end) return false;
    *out = v;
    return true;
}

static bool parse_ull(const char *tok, unsigned long long *out) {
    if (!tok || !tok[0] || tok[0] == '-') return false;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(tok, &end, 10);
    if (errno || !end || *end) return false;
    *out = v;
    return true;
}

static bool pid_alive(long pid) {
    if (pid <= 0 || pid > 2147483647L) return false;
    if (kill((pid_t)pid, 0) == 0) return true;
    return errno == EPERM;
}

static void mesh_load_node(MonMeshNode *n, const char *cache_root,
                           MonMeshKind kind) {
    memset(n, 0, sizeof *n);
    if (!cache_root || !cache_root[0]) return;
    char path[MON_MESH_PATH_MAX];
    int written = snprintf(path, sizeof path, "%s/%s/status.json", cache_root,
                           mon_mesh_node_id(kind));
    if (written < 0 || (size_t)written >= sizeof path) return;
    char *data = NULL;
    if (mon_read_small_file(path, MON_MESH_STATUS_MAX, &data, NULL, NULL, 0) != 0)
        return;
    char node_id[40] = "";
    char present[16] = "";
    if (!mon_json_get_field(data, "node", node_id, sizeof node_id) ||
        strcmp(node_id, mon_mesh_node_id(kind)) != 0 ||
        !mon_json_get_field(data, "present", present, sizeof present) ||
        strcmp(present, "true") != 0) {
        free(data);
        return;
    }
    char tok[64] = "";
    long pid = 0;
    bool has_pid = mon_json_get_field(data, "pid", tok, sizeof tok) &&
                   parse_long(tok, &pid);
    if (has_pid && !pid_alive(pid)) {
        free(data);
        return;
    }
    if (kind != MON_MESH_ATFIND && !has_pid) {
        free(data);
        return;
    }
    n->present = true;
    n->pid = has_pid ? pid : 0;
    mon_json_get_field(data, "version", n->version, sizeof n->version);
    if (mon_json_get_field(data, "updated", tok, sizeof tok)) {
        long u = 0;
        if (parse_long(tok, &u)) n->updated = u;
    }
    if (kind == MON_MESH_TERMINAL) {
        mon_json_get_field(data, "cwd", n->path, sizeof n->path);
        mon_json_get_field(data, "theme", n->theme, sizeof n->theme);
        mon_json_get_field(data, "branch", n->branch, sizeof n->branch);
    } else if (kind == MON_MESH_ATEX) {
        mon_json_get_field(data, "cwd", n->path, sizeof n->path);
    } else if (kind == MON_MESH_ATFIND) {
        mon_json_get_field(data, "root", n->path, sizeof n->path);
        if (mon_json_get_field(data, "entries", tok, sizeof tok)) {
            unsigned long long v = 0;
            if (parse_ull(tok, &v)) n->entries = v;
        }
    } else if (kind == MON_MESH_EDIT) {
        mon_json_get_field(data, "path", n->path, sizeof n->path);
        mon_json_get_field(data, "lang", n->lang, sizeof n->lang);
        mon_json_get_field(data, "theme", n->theme, sizeof n->theme);
    } else if (kind == MON_MESH_DISK) {
        mon_json_get_field(data, "root", n->path, sizeof n->path);
        mon_json_get_field(data, "state", n->theme, sizeof n->theme);
        if (mon_json_get_field(data, "disk", tok, sizeof tok)) {
            unsigned long long v = 0;
            if (parse_ull(tok, &v)) n->disk = v;
        }
    }
    free(data);
}

void mon_mesh_load_root(MonMesh *mesh, const char *cache_root) {
    if (!mesh) return;
    memset(mesh, 0, sizeof *mesh);
    for (int k = 0; k < MON_MESH_COUNT; k++)
        mesh_load_node(&mesh->node[k], cache_root, (MonMeshKind)k);
}

void mon_mesh_load(MonMesh *mesh) {
    if (!mesh) return;
    char *root = mon_mesh_cache_root();
    mon_mesh_load_root(mesh, root);
    free(root);
}

static void format_count(char *out, size_t outsz, unsigned long long v) {
    if (v < 1000ULL)
        snprintf(out, outsz, "%llu", v);
    else if (v < 1000000ULL)
        snprintf(out, outsz, "%.1fK", (double)v / 1000.0);
    else if (v < 1000000000ULL)
        snprintf(out, outsz, "%.1fM", (double)v / 1000000.0);
    else
        snprintf(out, outsz, "%.1fB", (double)v / 1000000000.0);
}

static const char *base_name(const char *path) {
    if (!path || !path[0]) return "";
    const char *slash = strrchr(path, '/');
    return slash && slash[1] ? slash + 1 : path;
}

char *mon_mesh_summary(const MonMesh *mesh) {
    if (!mesh) return NULL;
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f) return NULL;
    int shown = 0;
    for (int k = 0; k < MON_MESH_COUNT; k++) {
        const MonMeshNode *n = &mesh->node[k];
        if (!n->present) continue;
        if (shown++) fputs("   ", f);
        fputs("● ", f);
        if (k == MON_MESH_TERMINAL) {
            fprintf(f, "Terminal %s", base_name(n->path));
            if (!n->path[0]) fputs("running", f);
            if (n->theme[0]) fprintf(f, " (%s)", n->theme);
        } else if (k == MON_MESH_ATEX) {
            fprintf(f, "ATEX %s", n->path[0] ? base_name(n->path) : "running");
        } else if (k == MON_MESH_ATFIND) {
            char cnt[32];
            format_count(cnt, sizeof cnt, n->entries);
            fprintf(f, "AT-Find %s files", cnt);
        } else if (k == MON_MESH_EDIT) {
            fprintf(f, "Edit %s", n->path[0] ? base_name(n->path) : "idle");
        } else if (k == MON_MESH_DISK) {
            fprintf(f, "Disk %s", n->path[0] ? base_name(n->path) : "idle");
            if (n->theme[0]) fprintf(f, " (%s)", n->theme);
        }
    }
    if (fclose(f) != 0) {
        free(buf);
        return NULL;
    }
    if (!shown) {
        free(buf);
        return NULL;
    }
    return buf;
}

char *mon_mesh_details(const MonMesh *mesh) {
    if (!mesh) return NULL;
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f) return NULL;
    int shown = 0;
    for (int k = 0; k < MON_MESH_COUNT; k++) {
        const MonMeshNode *n = &mesh->node[k];
        if (!n->present) continue;
        shown++;
        if (k == MON_MESH_TERMINAL) {
            fprintf(f, "ATLAS Terminal — %s", n->path[0] ? n->path : "?");
            if (n->theme[0]) fprintf(f, " (theme %s", n->theme);
            if (n->branch[0])
                fprintf(f, "%sbranch %s", n->theme[0] ? ", " : " (",
                        n->branch);
            if (n->theme[0] || n->branch[0]) fputs(")", f);
            if (n->version[0]) fprintf(f, " v%s", n->version);
        } else if (k == MON_MESH_ATEX) {
            fprintf(f, "ATEX — %s", n->path[0] ? n->path : "?");
            if (n->version[0]) fprintf(f, " (v%s)", n->version);
        } else if (k == MON_MESH_ATFIND) {
            fprintf(f, "AT-Find — %llu files indexed", n->entries);
            if (n->path[0]) fprintf(f, " at %s", n->path);
            if (n->version[0]) fprintf(f, " (v%s)", n->version);
        } else if (k == MON_MESH_EDIT) {
            fprintf(f, "ATLAS Edit — %s", n->path[0] ? n->path : "untitled");
            if (n->lang[0]) fprintf(f, " (%s)", n->lang);
            if (n->theme[0]) fprintf(f, ", theme %s", n->theme);
            if (n->version[0]) fprintf(f, " v%s", n->version);
        } else if (k == MON_MESH_DISK) {
            char sz[32];
            mon_format_bytes(n->disk, sz, sizeof sz);
            fprintf(f, "ATLAS Disk — %s", n->path[0] ? n->path : "?");
            if (n->theme[0]) fprintf(f, " (%s", n->theme);
            if (n->disk > 0)
                fprintf(f, "%s%s", n->theme[0] ? ", " : " (", sz);
            if (n->theme[0] || n->disk > 0) fputs(")", f);
            if (n->version[0]) fprintf(f, " v%s", n->version);
        }
        fputc('\n', f);
    }
    if (fclose(f) != 0) {
        free(buf);
        return NULL;
    }
    if (!shown) {
        free(buf);
        return NULL;
    }
    return buf;
}

char *mon_mesh_json(const MonMesh *mesh) {
    if (!mesh) return NULL;
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f) return NULL;
    fputs("{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\""
          MON_VERSION "\",\"mesh\":{",
          f);
    for (int k = 0; k < MON_MESH_COUNT; k++) {
        const MonMeshNode *n = &mesh->node[k];
        if (k) fputc(',', f);
        mon_json_string(f, mon_mesh_node_id((MonMeshKind)k));
        fputc(':', f);
        if (!n->present) {
            fputs("{\"present\":false}", f);
            continue;
        }
        fputs("{\"present\":true", f);
        if (n->pid) fprintf(f, ",\"pid\":%ld", n->pid);
        if (n->updated) fprintf(f, ",\"updated\":%ld", n->updated);
        fputs(",\"version\":", f);
        mon_json_string(f, n->version);
        if (k == MON_MESH_TERMINAL) {
            fputs(",\"cwd\":", f);
            mon_json_string(f, n->path);
            fputs(",\"theme\":", f);
            mon_json_string(f, n->theme);
            fputs(",\"branch\":", f);
            mon_json_string(f, n->branch);
        } else if (k == MON_MESH_ATEX) {
            fputs(",\"cwd\":", f);
            mon_json_string(f, n->path);
        } else if (k == MON_MESH_ATFIND) {
            fprintf(f, ",\"entries\":%llu", n->entries);
            fputs(",\"root\":", f);
            mon_json_string(f, n->path);
        } else if (k == MON_MESH_EDIT) {
            fputs(",\"path\":", f);
            mon_json_string(f, n->path);
            fputs(",\"lang\":", f);
            mon_json_string(f, n->lang);
            fputs(",\"theme\":", f);
            mon_json_string(f, n->theme);
        } else if (k == MON_MESH_DISK) {
            fputs(",\"root\":", f);
            mon_json_string(f, n->path);
            fputs(",\"state\":", f);
            mon_json_string(f, n->theme);
            fprintf(f, ",\"disk\":%llu", n->disk);
        }
        fputc('}', f);
    }
    fputs("}}\n", f);
    if (fclose(f) != 0) {
        free(buf);
        return NULL;
    }
    return buf;
}

int mon_mesh_print(bool json) {
    MonMesh mesh;
    mon_mesh_load(&mesh);
    if (json) {
        char *out = mon_mesh_json(&mesh);
        if (!out) return 1;
        fputs(out, stdout);
        free(out);
        return 0;
    }
    for (int k = 0; k < MON_MESH_COUNT; k++) {
        const MonMeshNode *n = &mesh.node[k];
        printf("%s\t%s", mon_mesh_node_id((MonMeshKind)k),
               n->present ? "present" : "absent");
        if (n->present) {
            if (n->version[0]) printf("\tversion=%s", n->version);
            if (k == MON_MESH_ATFIND) {
                printf("\tentries=%llu", n->entries);
                if (n->path[0]) printf("\troot=%s", n->path);
            } else {
                if (n->path[0]) printf("\tpath=%s", n->path);
                if (n->theme[0]) printf("\ttheme=%s", n->theme);
                if (n->branch[0]) printf("\tbranch=%s", n->branch);
            }
        }
        putchar('\n');
    }
    return 0;
}
