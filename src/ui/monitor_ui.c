#include "ui/monitor_ui.h"

#include "core/mesh.h"
#include "core/monitor.h"
#include "core/status.h"
#include "core/util.h"

#include <gtk/gtk.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HIST_LEN 120
#define MON_PI 3.14159265358979323846
#define PROC_HEADER_H 28
#define PROC_ROW_H 24
#define COL_PID_EDGE 82
#define COL_CPU_EDGE 170
#define COL_MEM_EDGE 262
#define COL_STATE_EDGE 300

typedef struct {
    const char *id;
    const char *name;
    const char *bg;
    const char *panel;
    const char *card;
    const char *border;
    const char *text;
    const char *dim;
    const char *accent;
    const char *accent2;
    const char *good;
    const char *warn;
} UiTheme;

static const UiTheme themes[] = {
    {"rose", "Rose",
     "#0b1020", "#121a2e", "#162038", "#26324f", "#e6edf9", "#8b9bb8",
     "#f472b6", "#60a5fa", "#34d399", "#fb923c"},
    {"aurora", "Aurora",
     "#07120f", "#0e1f1a", "#132a23", "#1f3d33", "#e3f5ee", "#7fa89a",
     "#34d399", "#22d3ee", "#a3e635", "#fbbf24"},
    {"amber", "Amber",
     "#130d08", "#1f150d", "#291c12", "#42301f", "#f9eee2", "#b09680",
     "#fbbf24", "#fb7185", "#4ade80", "#f97316"},
    {"ice", "Ice",
     "#070d17", "#0d1728", "#122037", "#1f3352", "#e2efff", "#7f9bc3",
     "#38bdf8", "#a78bfa", "#34d399", "#fbbf24"},
};
#define THEME_COUNT ((int)(sizeof themes / sizeof themes[0]))

/* Process sort keys (also stored in the config file). */
enum { SORT_CPU = 0, SORT_MEM, SORT_PID, SORT_NAME };
static const char *sort_ids[] = {"cpu", "mem", "pid", "name"};

enum { METER_CPU = 0, METER_MEM, METER_SWAP };
enum { GRAPH_CPU = 0, GRAPH_MEM, GRAPH_NET };

typedef struct App App;
typedef struct {
    App *app;
    int kind;
} Meter;
typedef struct {
    App *app;
    int kind;
} Graph;

typedef struct {
    int refresh_ms;
    int theme;
    int sort_key;
    bool sort_desc;
    bool show_cores;
} Prefs;

struct App {
    GtkWidget *window;
    GtkWidget *cpu_value, *cpu_sub;
    GtkWidget *mem_value, *mem_sub;
    GtkWidget *swap_value, *swap_sub;
    GtkWidget *net_value, *net_sub;
    GtkWidget *uptime_value, *uptime_sub;
    GtkWidget *proc_value, *proc_sub;
    GtkWidget *proc_area;
    GtkWidget *proc_detail;
    GtkWidget *proc_filter;
    GtkWidget *cpu_meter, *mem_meter, *swap_meter;
    GtkWidget *graph_cpu, *graph_mem, *graph_net;
    GtkWidget *cores_area;
    GtkWidget *status;
    GtkWidget *pause_btn;
    GtkWidget *prefs_btn;
    GtkWidget *prefs_pop;
    GtkWidget *refresh_combo;
    GtkWidget *theme_combo;
    GtkWidget *cores_check;
    GtkCssProvider *css;

    Prefs prefs;
    const UiTheme *theme;

    MonState state;
    MonSample sample;
    bool have_sample;
    bool paused;
    guint timer_id;
    bool destroyed;

    double cpu_hist[HIST_LEN];
    double mem_hist[HIST_LEN];
    double net_rx_hist[HIST_LEN];
    double net_tx_hist[HIST_LEN];
    int hist_count;

    char filter[128];
    int matches[MON_MAX_PROCS];
    int nmatches;
    int proc_selected;
    int proc_scroll;
    long selected_pid;

    Meter meters[3];
    Graph graphs[3];
};

static App g_app;

/* ---------- small helpers ---------- */

static bool parse_hex(const char *hex, double *r, double *g, double *b) {
    if (!hex || hex[0] != '#' || strlen(hex) < 7) return false;
    unsigned v = 0;
    for (int i = 1; i <= 6; i++) {
        char c = hex[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else return false;
        v = (v << 4) | d;
    }
    *r = ((v >> 16) & 0xFF) / 255.0;
    *g = ((v >> 8) & 0xFF) / 255.0;
    *b = (v & 0xFF) / 255.0;
    return true;
}

static void set_color(cairo_t *cr, const char *hex, double alpha) {
    double r = 0.8, g = 0.8, b = 0.8;
    parse_hex(hex, &r, &g, &b);
    cairo_set_source_rgba(cr, r, g, b, alpha);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
                         double r) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2.0) r = w / 2.0;
    if (r > h / 2.0) r = h / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -MON_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, MON_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, MON_PI / 2.0, MON_PI);
    cairo_arc(cr, x + r, y + r, r, MON_PI, 3.0 * MON_PI / 2.0);
    cairo_close_path(cr);
}

static void draw_text(cairo_t *cr, double x, double y, const char *font,
                      const char *color, double alpha, const char *text,
                      bool right_align) {
    if (!text || !text[0]) return;
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(layout, text, -1);
    if (right_align) {
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(layout, &tw, &th);
        x -= tw;
    }
    set_color(cr, color, alpha);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

static void draw_text_ellipsized(cairo_t *cr, double x, double y, double maxw,
                                 const char *font, const char *color,
                                 double alpha, const char *text) {
    if (!text || !text[0] || maxw < 8) return;
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    pango_layout_set_width(layout, (int)(maxw * PANGO_SCALE));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_text(layout, text, -1);
    set_color(cr, color, alpha);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

/* ---------- preferences ---------- */

static char *prefs_path(void) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0])
        return g_build_filename(xdg, "atlas-monitor", "monitor.conf", NULL);
    const char *home = getenv("HOME");
    if (!home || !home[0]) return NULL;
    return g_build_filename(home, ".config", "atlas-monitor", "monitor.conf",
                            NULL);
}

static int theme_index(const char *id) {
    if (id) {
        for (int i = 0; i < THEME_COUNT; i++)
            if (strcmp(id, themes[i].id) == 0) return i;
    }
    return 0;
}

static void prefs_defaults(Prefs *pr) {
    pr->refresh_ms = 1000;
    pr->theme = 0;
    pr->sort_key = SORT_CPU;
    pr->sort_desc = true;
    pr->show_cores = true;
}

static void prefs_load(Prefs *pr) {
    prefs_defaults(pr);
    char *path = prefs_path();
    if (!path) return;
    FILE *f = fopen(path, "r");
    g_free(path);
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = g_strstrip(line);
        char *val = g_strstrip(eq + 1);
        if (!key[0] || !val[0]) continue;
        if (strcmp(key, "refresh_ms") == 0) {
            long v = strtol(val, NULL, 10);
            if (v == 500 || v == 1000 || v == 2000 || v == 5000)
                pr->refresh_ms = (int)v;
        } else if (strcmp(key, "theme") == 0) {
            pr->theme = theme_index(val);
        } else if (strcmp(key, "sort") == 0) {
            for (int i = 0; i < 4; i++)
                if (strcmp(val, sort_ids[i]) == 0) pr->sort_key = i;
        } else if (strcmp(key, "sort_desc") == 0) {
            if (strcmp(val, "true") == 0 || strcmp(val, "1") == 0)
                pr->sort_desc = true;
            else if (strcmp(val, "false") == 0 || strcmp(val, "0") == 0)
                pr->sort_desc = false;
        } else if (strcmp(key, "show_cores") == 0) {
            if (strcmp(val, "true") == 0 || strcmp(val, "1") == 0)
                pr->show_cores = true;
            else if (strcmp(val, "false") == 0 || strcmp(val, "0") == 0)
                pr->show_cores = false;
        }
    }
    fclose(f);
}

static void prefs_save(const Prefs *pr) {
    char *path = prefs_path();
    if (!path) return;
    char *dir = g_path_get_dirname(path);
    if (dir) g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    char *data = g_strdup_printf(
        "# atlas-monitor preferences\n"
        "refresh_ms=%d\ntheme=%s\nsort=%s\nsort_desc=%s\nshow_cores=%s\n",
        pr->refresh_ms, themes[pr->theme].id, sort_ids[pr->sort_key],
        pr->sort_desc ? "true" : "false", pr->show_cores ? "true" : "false");
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
    g_free(path);
}

/* ---------- CSS ---------- */

static void apply_theme_css(App *app) {
    const UiTheme *t = app->theme;
    char *css = g_strdup_printf(
        "window.mon-window { background-color: %s; color: %s; }\n"
        "headerbar.mon-header { background-image: none; background-color: %s;"
        " color: %s; border-bottom: 1px solid %s; box-shadow: none;"
        " min-height: 44px; padding: 0 8px; }\n"
        "headerbar.mon-header button { background-image: none;"
        " background-color: %s; color: %s; border: 1px solid %s;"
        " border-radius: 8px; box-shadow: none; padding: 5px 10px;"
        " min-height: 0; min-width: 0; }\n"
        "headerbar.mon-header button:hover { background-color: %s; }\n"
        "headerbar.mon-header button:checked { background-color: %s;"
        " color: %s; border-color: %s; }\n"
        ".mon-title { font-weight: 700; font-size: 11.5pt; color: %s; }\n"
        ".mon-subtitle { font-size: 8.5pt; color: %s; }\n"
        ".mon-card { background-color: %s; border: 1px solid %s;"
        " border-radius: 12px; padding: 9px 13px; }\n"
        ".mon-caption { font-size: 8pt; font-weight: 700; color: %s; }\n"
        ".mon-value { font-size: 17pt; font-weight: 700; color: %s; }\n"
        ".mon-value-small { font-size: 12.5pt; font-weight: 700; color: %s; }\n"
        ".mon-sub { font-size: 8.5pt; color: %s; }\n"
        ".mon-proc-panel { background-color: %s; border: 1px solid %s;"
        " border-radius: 12px; padding: 10px 12px 7px 12px; }\n"
        ".mon-panel-title { font-size: 8pt; font-weight: 700; color: %s; }\n"
        ".mon-detail { font-family: monospace; font-size: 8.5pt; color: %s; }\n"
        ".mon-status { font-size: 8.5pt; color: %s; }\n"
        ".mon-badge { font-size: 8pt; font-weight: 700; color: %s; }\n"
        "entry.mon-filter { background-image: none; background-color: %s;"
        " color: %s; border: 1px solid %s; border-radius: 8px;"
        " padding: 3px 8px; box-shadow: none; min-height: 0; }\n"
        "entry.mon-filter:focus { border-color: %s; }\n"
        "popover.mon-pop { background-color: %s; color: %s;"
        " border: 1px solid %s; border-radius: 10px; }\n"
        "popover.mon-pop label { color: %s; }\n"
        "popover.mon-pop .mon-pref-dim { color: %s; font-size: 8.5pt; }\n"
        "popover.mon-pop combobox button { background-image: none;"
        " background-color: %s; color: %s; border: 1px solid %s;"
        " border-radius: 6px; box-shadow: none; min-height: 0;"
        " padding: 4px 8px; }\n"
        "popover.mon-pop combobox arrow { color: %s; }\n"
        "popover.mon-pop checkbutton { color: %s; }\n",
        t->bg, t->text, t->bg, t->text, t->border, t->card, t->text, t->border,
        t->border, t->accent, t->bg, t->accent, t->text, t->dim, t->card,
        t->border, t->dim, t->text, t->text, t->dim, t->card, t->border, t->dim,
        t->dim, t->dim, t->accent, t->bg, t->text, t->border, t->accent,
        t->panel, t->text, t->border, t->text, t->dim, t->card, t->text,
        t->border, t->dim, t->text);
    gtk_css_provider_load_from_data(app->css, css, -1, NULL);
    g_free(css);
}

static void add_class(GtkWidget *w, const char *cls) {
    gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
}

static GtkWidget *make_label(const char *text, const char *cls, float xalign) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), xalign);
    if (cls) add_class(l, cls);
    return l;
}

/* ---------- formatting ---------- */

static void format_uptime(double seconds, char *out, size_t outsz) {
    if (seconds < 0) seconds = 0;
    unsigned long long s = (unsigned long long)seconds;
    unsigned long long days = s / 86400;
    unsigned long long hours = (s % 86400) / 3600;
    unsigned long long mins = (s % 3600) / 60;
    if (days > 0)
        snprintf(out, outsz, "%llud %lluh %llum", days, hours, mins);
    else if (hours > 0)
        snprintf(out, outsz, "%lluh %llum", hours, mins);
    else
        snprintf(out, outsz, "%llum", mins);
}

/* ---------- process sorting / selection ---------- */

static int proc_compare(const App *app, const MonProc *a, const MonProc *b) {
    int cmp = 0;
    switch (app->prefs.sort_key) {
    case SORT_MEM:
        if (a->rss_kb != b->rss_kb) cmp = a->rss_kb > b->rss_kb ? -1 : 1;
        else if (a->cpu_pct != b->cpu_pct) cmp = a->cpu_pct > b->cpu_pct ? -1 : 1;
        break;
    case SORT_PID:
        if (a->pid != b->pid) cmp = a->pid < b->pid ? -1 : 1;
        break;
    case SORT_NAME: {
        int c = g_ascii_strcasecmp(a->name, b->name);
        if (c != 0) cmp = c;
        break;
    }
    case SORT_CPU:
    default:
        if (a->cpu_pct != b->cpu_pct) cmp = a->cpu_pct > b->cpu_pct ? -1 : 1;
        else if (a->rss_kb != b->rss_kb) cmp = a->rss_kb > b->rss_kb ? -1 : 1;
        break;
    }
    if (cmp == 0 && a->pid != b->pid) cmp = a->pid < b->pid ? -1 : 1;
    return app->prefs.sort_desc ? cmp : -cmp;
}

static int proc_matches(const MonProc *p, const char *needle) {
    if (!needle || !needle[0]) return 1;
    char pidbuf[32];
    snprintf(pidbuf, sizeof pidbuf, "%ld", p->pid);
    if (strstr(pidbuf, needle)) return 1;
    char *folded = g_utf8_casefold(p->name, -1);
    bool hit = folded && strstr(folded, needle) != NULL;
    g_free(folded);
    if (hit) return 1;
    folded = g_utf8_casefold(p->cmd[0] ? p->cmd : p->name, -1);
    hit = folded && strstr(folded, needle) != NULL;
    g_free(folded);
    return hit ? 1 : 0;
}

static int proc_visible_rows(const App *app) {
    int h = gtk_widget_get_allocated_height(app->proc_area);
    if (h <= 1) h = 250;
    int avail = h - PROC_HEADER_H - 1;
    int rows = (avail + 4) / PROC_ROW_H;
    if (rows < 1) rows = 1;
    return rows;
}

static void update_proc_detail(App *app) {
    if (!app->proc_detail) return;
    if (!app->have_sample || app->nmatches == 0) {
        gtk_label_set_text(GTK_LABEL(app->proc_detail),
                           app->filter[0]
                               ? "No tracked processes match this filter."
                               : "Waiting for process samples…");
        return;
    }
    if (app->proc_selected < 0) app->proc_selected = 0;
    if (app->proc_selected >= app->nmatches)
        app->proc_selected = app->nmatches - 1;
    const MonProc *p =
        &app->sample.top[app->matches[app->proc_selected]];
    char rss[32], buf[512];
    mon_format_bytes(p->rss_kb * 1024ULL, rss, sizeof rss);
    snprintf(buf, sizeof buf, "PID %ld  ·  %c  ·  %.1f%% CPU  ·  %s RSS  ·  %s",
             p->pid, p->state ? p->state : '?', p->cpu_pct, rss,
             p->cmd[0] ? p->cmd : p->name);
    gtk_label_set_text(GTK_LABEL(app->proc_detail), buf);
    gtk_widget_set_tooltip_text(app->proc_detail, buf);
}

static void ensure_selected_visible(App *app) {
    int visible = proc_visible_rows(app);
    if (app->proc_selected < app->proc_scroll) app->proc_scroll = app->proc_selected;
    if (app->proc_selected >= app->proc_scroll + visible)
        app->proc_scroll = app->proc_selected - visible + 1;
    int maxs = app->nmatches - visible;
    if (maxs < 0) maxs = 0;
    if (app->proc_scroll > maxs) app->proc_scroll = maxs;
    if (app->proc_scroll < 0) app->proc_scroll = 0;
}

static void rebuild_matches(App *app) {
    const MonSample *s = &app->sample;
    char *needle = app->filter[0] ? g_utf8_casefold(app->filter, -1) : NULL;
    if (needle && !needle[0]) {
        g_free(needle);
        needle = NULL;
    }
    app->nmatches = 0;
    for (int i = 0; i < s->ntop && i < MON_MAX_PROCS; i++) {
        if (proc_matches(&s->top[i], needle)) app->matches[app->nmatches++] = i;
    }
    g_free(needle);
    /* Insertion sort (at most 64 entries) with the active column ordering. */
    for (int i = 1; i < app->nmatches; i++) {
        int key = app->matches[i];
        const MonProc *kp = &s->top[key];
        int j = i - 1;
        while (j >= 0 &&
               proc_compare(app, kp, &s->top[app->matches[j]]) < 0) {
            app->matches[j + 1] = app->matches[j];
            j--;
        }
        app->matches[j + 1] = key;
    }
    int found = -1;
    if (app->selected_pid > 0) {
        for (int k = 0; k < app->nmatches; k++) {
            if (s->top[app->matches[k]].pid == app->selected_pid) {
                found = k;
                break;
            }
        }
    }
    if (found >= 0) {
        app->proc_selected = found;
    } else {
        app->proc_selected = 0;
        app->selected_pid =
            app->nmatches ? s->top[app->matches[0]].pid : 0;
    }
    ensure_selected_visible(app);
    update_proc_detail(app);
}

static void select_row(App *app, int row) {
    if (row < 0) row = 0;
    if (app->nmatches > 0 && row >= app->nmatches) row = app->nmatches - 1;
    app->proc_selected = row;
    if (app->nmatches > 0)
        app->selected_pid = app->sample.top[app->matches[row]].pid;
    else
        app->selected_pid = 0;
    ensure_selected_visible(app);
    update_proc_detail(app);
    gtk_widget_queue_draw(app->proc_area);
}

static void cycle_sort(App *app) {
    app->prefs.sort_key = (app->prefs.sort_key + 1) % 4;
    app->prefs.sort_desc = app->prefs.sort_key == SORT_CPU ||
                           app->prefs.sort_key == SORT_MEM;
    prefs_save(&app->prefs);
    if (app->have_sample) rebuild_matches(app);
    gtk_widget_queue_draw(app->proc_area);
}

/* ---------- HUD cards ---------- */

static void update_cards(App *app) {
    const MonSample *s = &app->sample;
    char a[96], b[256], c[128];
    snprintf(a, sizeof a, "%.1f%%", s->cpu_pct);
    gtk_label_set_text(GTK_LABEL(app->cpu_value), a);
    snprintf(b, sizeof b, "%d cores · load %.2f %.2f %.2f", s->ncpu,
             s->load[0], s->load[1], s->load[2]);
    gtk_label_set_text(GTK_LABEL(app->cpu_sub), b);

    snprintf(a, sizeof a, "%.1f%%", s->mem_pct);
    gtk_label_set_text(GTK_LABEL(app->mem_value), a);
    char used[32], total[32];
    mon_format_bytes(s->mem_used_kb * 1024ULL, used, sizeof used);
    mon_format_bytes(s->mem_total_kb * 1024ULL, total, sizeof total);
    snprintf(b, sizeof b, "%s / %s", used, total);
    gtk_label_set_text(GTK_LABEL(app->mem_sub), b);

    snprintf(a, sizeof a, "%.1f%%", s->swap_pct);
    gtk_label_set_text(GTK_LABEL(app->swap_value), a);
    char sused[32], stotal[32];
    mon_format_bytes(s->swap_used_kb * 1024ULL, sused, sizeof sused);
    mon_format_bytes(s->swap_total_kb * 1024ULL, stotal, sizeof stotal);
    snprintf(b, sizeof b, "%s / %s", sused, stotal);
    gtk_label_set_text(GTK_LABEL(app->swap_sub), b);

    char rxr[32], txr[32], rxt[32], txt_total[32];
    mon_format_bytes((unsigned long long)s->net_rx_rate, rxr, sizeof rxr);
    mon_format_bytes((unsigned long long)s->net_tx_rate, txr, sizeof txr);
    mon_format_bytes(s->net_rx_bytes, rxt, sizeof rxt);
    mon_format_bytes(s->net_tx_bytes, txt_total, sizeof txt_total);
    snprintf(a, sizeof a, "↓ %s/s", rxr);
    gtk_label_set_text(GTK_LABEL(app->net_value), a);
    snprintf(c, sizeof c, "↑ %s/s · total ↓ %s ↑ %s", txr, rxt, txt_total);
    gtk_label_set_text(GTK_LABEL(app->net_sub), c);

    format_uptime(s->uptime, a, sizeof a);
    gtk_label_set_text(GTK_LABEL(app->uptime_value), a);
    snprintf(b, sizeof b, "%llu running · %.1fs sample", s->running,
             s->interval);
    gtk_label_set_text(GTK_LABEL(app->uptime_sub), b);

    snprintf(a, sizeof a, "%llu", s->procs);
    gtk_label_set_text(GTK_LABEL(app->proc_value), a);
    if (app->filter[0])
        snprintf(b, sizeof b, "%d matching · %d tracked", app->nmatches,
                 s->ntop);
    else
        snprintf(b, sizeof b, "top %d of %d tracked",
                 app->nmatches < proc_visible_rows(app) ? app->nmatches
                                                        : proc_visible_rows(app),
                 s->ntop);
    gtk_label_set_text(GTK_LABEL(app->proc_sub), b);

    for (int i = 0; i < 3; i++) {
        if (app->meters[i].kind == METER_CPU && app->cpu_meter)
            gtk_widget_queue_draw(app->cpu_meter);
        if (app->meters[i].kind == METER_MEM && app->mem_meter)
            gtk_widget_queue_draw(app->mem_meter);
        if (app->meters[i].kind == METER_SWAP && app->swap_meter)
            gtk_widget_queue_draw(app->swap_meter);
    }
    gtk_widget_queue_draw(app->proc_area);
}

static gboolean draw_meter_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    Meter *m = data;
    App *app = m->app;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    const UiTheme *t = app->theme;
    double pct = 0.0;
    const char *color = t->accent;
    if (app->have_sample) {
        if (m->kind == METER_CPU) pct = app->sample.cpu_pct;
        else if (m->kind == METER_MEM) pct = app->sample.mem_pct;
        else if (m->kind == METER_SWAP) pct = app->sample.swap_pct;
    }
    if (m->kind == METER_MEM) color = t->accent2;
    if (m->kind == METER_SWAP) color = t->warn;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    double h = 5.0;
    double y = (height - h) / 2.0;
    rounded_rect(cr, 0, y, width, h, h / 2.0);
    set_color(cr, t->border, 0.9);
    cairo_fill(cr);
    double fw = width * pct / 100.0;
    if (fw > 0.5) {
        rounded_rect(cr, 0, y, fw, h, h / 2.0);
        set_color(cr, color, 1.0);
        cairo_fill(cr);
    }
    return FALSE;
}

/* ---------- history + graphs ---------- */

static void push_history(App *app, double *hist, double value) {
    if (app->hist_count < HIST_LEN) {
        hist[app->hist_count] = value;
    } else {
        memmove(hist, hist + 1, (HIST_LEN - 1) * sizeof *hist);
        hist[HIST_LEN - 1] = value;
    }
}

static void draw_grid(cairo_t *cr, const UiTheme *t, double x, double y,
                      double w, double h) {
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_set_line_width(cr, 1.0);
    for (int i = 0; i <= 3; i++) {
        double gy = y + h * i / 3.0 + 0.5;
        set_color(cr, t->border, 0.45);
        cairo_move_to(cr, x, gy);
        cairo_line_to(cr, x + w, gy);
        cairo_stroke(cr);
    }
    for (int i = 1; i < 6; i++) {
        double gx = x + w * i / 6.0 + 0.5;
        set_color(cr, t->border, 0.22);
        cairo_move_to(cr, gx, y);
        cairo_line_to(cr, gx, y + h);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

/* Draws a smoothed line plus gradient fill for values scaled to [0,maxv]. */
static void draw_curve(cairo_t *cr, const UiTheme *t, const double *hist,
                       int count, double x, double y, double w, double h,
                       double maxv, const char *color) {
    (void)t;
    if (count <= 0 || maxv <= 0) return;
    double step = w / (double)(HIST_LEN - 1);
    double start_x = x + w - (count - 1) * step;
    double pts_x[HIST_LEN], pts_y[HIST_LEN];
    for (int i = 0; i < count; i++) {
        double v = hist[i];
        if (v < 0) v = 0;
        if (v > maxv) v = maxv;
        pts_x[i] = start_x + i * step;
        pts_y[i] = y + h * (1.0 - v / maxv);
    }
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    if (count > 1) {
        /* Smooth filled area under the curve. */
        cairo_new_path(cr);
        cairo_move_to(cr, pts_x[0], y + h);
        cairo_line_to(cr, pts_x[0], pts_y[0]);
        for (int i = 0; i < count - 1; i++) {
            double xm = (pts_x[i] + pts_x[i + 1]) / 2.0;
            cairo_curve_to(cr, xm, pts_y[i], xm, pts_y[i + 1],
                           pts_x[i + 1], pts_y[i + 1]);
        }
        cairo_line_to(cr, pts_x[count - 1], y + h);
        cairo_close_path(cr);
        double r = 0.8, g = 0.8, b = 0.8;
        parse_hex(color, &r, &g, &b);
        cairo_pattern_t *pat = cairo_pattern_create_linear(0, y, 0, y + h);
        cairo_pattern_add_color_stop_rgba(pat, 0.0, r, g, b, 0.36);
        cairo_pattern_add_color_stop_rgba(pat, 1.0, r, g, b, 0.02);
        cairo_set_source(cr, pat);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);

        /* Stroke the curve. */
        cairo_new_path(cr);
        cairo_move_to(cr, pts_x[0], pts_y[0]);
        for (int i = 0; i < count - 1; i++) {
            double xm = (pts_x[i] + pts_x[i + 1]) / 2.0;
            cairo_curve_to(cr, xm, pts_y[i], xm, pts_y[i + 1],
                           pts_x[i + 1], pts_y[i + 1]);
        }
        set_color(cr, color, 1.0);
        cairo_set_line_width(cr, 2.0);
        cairo_stroke(cr);
    }
    /* Latest point dot. */
    double lx = pts_x[count - 1], ly = pts_y[count - 1];
    set_color(cr, color, 0.22);
    cairo_arc(cr, lx, ly, 6.0, 0, 2.0 * MON_PI);
    cairo_fill(cr);
    set_color(cr, color, 1.0);
    cairo_arc(cr, lx, ly, 3.0, 0, 2.0 * MON_PI);
    cairo_fill(cr);
    cairo_restore(cr);
}

static double hist_max(const double *a, const double *b, int count) {
    double m = 0;
    for (int i = 0; i < count; i++) {
        if (a && a[i] > m) m = a[i];
        if (b && b[i] > m) m = b[i];
    }
    return m;
}

static gboolean draw_graph_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    Graph *g = data;
    App *app = g->app;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    const UiTheme *t = app->theme;
    if (width < 20 || height < 20) return FALSE;

    rounded_rect(cr, 0.5, 0.5, width - 1.0, height - 1.0, 12.0);
    set_color(cr, t->card, 0.96);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    double gx = 14.0, gy = 38.0;
    double gw = width - 28.0, gh = height - 52.0;
    if (gw < 10) gw = 10;
    if (gh < 10) gh = 10;
    draw_grid(cr, t, gx, gy, gw, gh);

    char val[96];
    if (g->kind == GRAPH_CPU || g->kind == GRAPH_MEM) {
        bool mem = g->kind == GRAPH_MEM;
        const double *hist = mem ? app->mem_hist : app->cpu_hist;
        const char *color = mem ? t->accent2 : t->accent;
        double current =
            app->have_sample ? (mem ? app->sample.mem_pct : app->sample.cpu_pct)
                             : 0.0;
        draw_curve(cr, t, hist, app->hist_count, gx, gy, gw, gh, 100.0, color);
        draw_text(cr, 14, 11, "Sans Bold 8.5", t->dim, 1.0,
                  mem ? "MEMORY %" : "CPU %", false);
        snprintf(val, sizeof val, "%.1f%%", current);
        draw_text(cr, width - 14, 8, "Sans Bold 12.5", color, 1.0, val, true);
        char lo[48];
        snprintf(lo, sizeof lo, "last %d samples", app->hist_count);
        draw_text(cr, width - 14, height - 17, "Sans 7.5", t->dim, 0.8, lo,
                  true);
        draw_text(cr, 14, height - 17, "Sans 7.5", t->dim, 0.8, "100%", false);
    } else {
        char rx[32], tx[32];
        mon_format_bytes((unsigned long long)(app->have_sample
                                                  ? app->sample.net_rx_rate
                                                  : 0.0),
                         rx, sizeof rx);
        mon_format_bytes((unsigned long long)(app->have_sample
                                                  ? app->sample.net_tx_rate
                                                  : 0.0),
                         tx, sizeof tx);
        double m = hist_max(app->net_rx_hist, app->net_tx_hist, app->hist_count);
        if (m < 1024.0) m = 1024.0;
        draw_curve(cr, t, app->net_rx_hist, app->hist_count, gx, gy, gw, gh, m,
                   t->accent);
        draw_curve(cr, t, app->net_tx_hist, app->hist_count, gx, gy, gw, gh, m,
                   t->accent2);
        draw_text(cr, 14, 11, "Sans Bold 8.5", t->dim, 1.0,
                  "NETWORK ↓ / ↑", false);
        snprintf(val, sizeof val, "↓ %s/s  ↑ %s/s", rx, tx);
        draw_text(cr, width - 14, 9, "Sans Bold 10", t->accent, 1.0, val, true);
        char scale[64];
        mon_format_bytes((unsigned long long)m, scale, sizeof scale);
        char lbl[96];
        snprintf(lbl, sizeof lbl, "peak %s/s", scale);
        draw_text(cr, 14, height - 17, "Sans 7.5", t->dim, 0.8, lbl, false);
        draw_text(cr, width - 14, height - 17, "Sans 7.5", t->dim, 0.8,
                  "rx", true);
        draw_text(cr, width - 36, height - 17, "Sans 7.5", t->accent2, 0.9,
                  "tx", true);
    }
    return FALSE;
}

static gboolean draw_cores_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    const UiTheme *t = app->theme;
    if (width < 20 || height < 20) return FALSE;

    rounded_rect(cr, 0.5, 0.5, width - 1.0, height - 1.0, 12.0);
    set_color(cr, t->card, 0.96);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    draw_text(cr, 14, 9, "Sans Bold 8.5", t->dim, 1.0, "PER-CORE", false);

    int ncpu = app->have_sample ? app->sample.ncpu : 0;
    if (ncpu <= 0) {
        draw_text(cr, 14, 32, "Sans 9", t->dim, 0.8,
                  "No per-core data available", false);
        return FALSE;
    }
    if (ncpu > MON_MAX_CPUS) ncpu = MON_MAX_CPUS;
    double pad = 12.0, gap = 5.0;
    double top = 28.0;
    double avail_w = width - pad * 2;
    double avail_h = height - top - 8.0;
    if (avail_h < 16) avail_h = 16;
    int cols = (int)((avail_w + gap) / (62.0 + gap));
    if (cols < 1) cols = 1;
    if (cols > ncpu) cols = ncpu;
    int rows = (ncpu + cols - 1) / cols;
    if (rows < 1) rows = 1;
    double cw = (avail_w - gap * (cols - 1)) / cols;
    double ch = (avail_h - gap * (rows - 1)) / rows;
    if (cw < 4 || ch < 4) return FALSE;
    for (int i = 0; i < ncpu; i++) {
        double pct = app->sample.per_cpu[i];
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        int cx = i % cols, cy = i / cols;
        double x = pad + cx * (cw + gap);
        double y = top + cy * (ch + gap);
        rounded_rect(cr, x, y, cw, ch, 5.0);
        set_color(cr, t->panel, 1.0);
        cairo_fill_preserve(cr);
        set_color(cr, t->border, 0.7);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);

        double fh = (ch - 2.0) * pct / 100.0;
        if (fh > 1.0) {
            cairo_save(cr);
            rounded_rect(cr, x + 1.0, y + 1.0, cw - 2.0, ch - 2.0, 4.0);
            cairo_clip(cr);
            const char *col = pct >= 90 ? t->warn
                             : pct >= 70 ? t->accent2
                                         : t->accent;
            set_color(cr, col, 0.82);
            cairo_rectangle(cr, x + 1.0, y + ch - 1.0 - fh, cw - 2.0, fh);
            cairo_fill(cr);
            cairo_restore(cr);
        }
        if (cw >= 36 && ch >= 24) {
            char lbl[24];
            snprintf(lbl, sizeof lbl, "C%d", i);
            draw_text(cr, x + 6, y + 4, "Sans Bold 7.5", t->text, 0.95, lbl,
                      false);
            if (cw >= 50) {
                snprintf(lbl, sizeof lbl, "%.0f%%", pct);
                draw_text(cr, x + cw - 6, y + ch - 16, "Sans Bold 7.5", t->text,
                          0.9, lbl, true);
            }
        }
    }
    return FALSE;
}

/* ---------- process table ---------- */

static void sort_arrow(char *out, size_t outsz, const char *label,
                       const App *app, int key) {
    if (app->prefs.sort_key == key)
        snprintf(out, outsz, "%s %s", label,
                 app->prefs.sort_desc ? "▼" : "▲");
    else
        snprintf(out, outsz, "%s", label);
}

static gboolean draw_proc_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    const UiTheme *t = app->theme;
    if (width < 100 || height < 40) return FALSE;

    char head[48];
    sort_arrow(head, sizeof head, "PID", app, SORT_PID);
    draw_text(cr, COL_PID_EDGE, 7, "Sans Bold 8", t->dim, 1.0, head, true);
    sort_arrow(head, sizeof head, "CPU %", app, SORT_CPU);
    draw_text(cr, COL_CPU_EDGE, 7, "Sans Bold 8", t->dim, 1.0, head, true);
    sort_arrow(head, sizeof head, "MEMORY", app, SORT_MEM);
    draw_text(cr, COL_MEM_EDGE, 7, "Sans Bold 8", t->dim, 1.0, head, true);
    draw_text(cr, COL_STATE_EDGE - 12, 7, "Sans Bold 8", t->dim, 1.0, "S",
              true);
    sort_arrow(head, sizeof head, "NAME", app, SORT_NAME);
    draw_text(cr, COL_STATE_EDGE + 8, 7, "Sans Bold 8", t->dim, 1.0, head,
              false);
    set_color(cr, t->border, 0.8);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 0, PROC_HEADER_H - 1.5);
    cairo_line_to(cr, width, PROC_HEADER_H - 1.5);
    cairo_stroke(cr);

    if (!app->have_sample) {
        draw_text(cr, width / 2.0 - 40, 60, "Sans 9.5", t->dim, 0.9,
                  "Sampling /proc…", false);
        return FALSE;
    }
    if (app->nmatches == 0) {
        draw_text(cr, 14, 42, "Sans 9.5", t->dim, 0.9,
                  app->filter[0] ? "No processes match this filter."
                                 : "No processes tracked.", false);
        return FALSE;
    }
    int visible = proc_visible_rows(app);
    int max_scroll = app->nmatches - visible;
    if (max_scroll < 0) max_scroll = 0;
    if (app->proc_scroll > max_scroll) app->proc_scroll = max_scroll;
    if (app->proc_scroll < 0) app->proc_scroll = 0;

    double max_cpu = (double)(app->sample.ncpu > 0 ? app->sample.ncpu : 1) * 100.0;
    double mem_total = (double)app->sample.mem_total_kb;
    double name_x = COL_STATE_EDGE + 8;
    double name_w = width - name_x - 14;
    if (name_w < 40) name_w = 40;
    /* Reserve a thin strip on the right for a scrollbar when needed. */
    if (app->nmatches > visible) name_w -= 10;
    for (int row = 0; row < visible; row++) {
        int idx = app->proc_scroll + row;
        if (idx >= app->nmatches) break;
        const MonProc *p = &app->sample.top[app->matches[idx]];
        double y = PROC_HEADER_H + row * PROC_ROW_H;
        if (y + PROC_ROW_H > height + 3) break;
        bool sel = idx == app->proc_selected;
        if (sel) {
            rounded_rect(cr, 2, y + 1, width - 4, PROC_ROW_H - 2, 6.0);
            set_color(cr, t->accent, 0.16);
            cairo_fill(cr);
            rounded_rect(cr, 2, y + 3, 3, PROC_ROW_H - 6, 1.5);
            set_color(cr, t->accent, 0.95);
            cairo_fill(cr);
        } else if (row % 2 == 1) {
            cairo_rectangle(cr, 2, y + 1, width - 4, PROC_ROW_H - 2);
            set_color(cr, t->text, 0.025);
            cairo_fill(cr);
        }
        /* CPU and MEM usage bars behind the numbers. */
        double cpu_w = (COL_CPU_EDGE - 94) *
                       (p->cpu_pct > max_cpu ? 1.0 : p->cpu_pct / max_cpu);
        if (cpu_w > 0.5) {
            rounded_rect(cr, 94, y + 5, cpu_w, PROC_ROW_H - 10, 3.0);
            set_color(cr, t->accent, sel ? 0.30 : 0.18);
            cairo_fill(cr);
        }
        if (mem_total > 0) {
            double frac = (double)p->rss_kb / mem_total;
            if (frac > 1.0) frac = 1.0;
            double mem_w = (COL_MEM_EDGE - 178) * frac;
            if (mem_w > 0.5) {
                rounded_rect(cr, 178, y + 5, mem_w, PROC_ROW_H - 10, 3.0);
                set_color(cr, t->accent2, sel ? 0.28 : 0.16);
                cairo_fill(cr);
            }
        }
        char num[64];
        double ty = y + 4;
        snprintf(num, sizeof num, "%ld", p->pid);
        draw_text(cr, COL_PID_EDGE - 4, ty, "Monospace 8.5", t->dim, 0.95, num,
                  true);
        snprintf(num, sizeof num, "%.1f%%", p->cpu_pct);
        draw_text(cr, COL_CPU_EDGE - 4, ty, "Monospace 8.5", t->text, 0.95, num,
                  true);
        mon_format_bytes(p->rss_kb * 1024ULL, num, sizeof num);
        draw_text(cr, COL_MEM_EDGE - 4, ty, "Monospace 8.5", t->text, 0.9, num,
                  true);
        char st[2] = {p->state ? p->state : '?', '\0'};
        const char *st_col = p->state == 'R' ? t->good
                             : p->state == 'Z' ? t->warn
                                               : t->dim;
        draw_text(cr, COL_STATE_EDGE - 15, ty, "Monospace 8.5", st_col, 1.0, st,
                  false);
        draw_text_ellipsized(cr, name_x, ty, name_w, "Sans 8.5", t->text, 0.95,
                             p->name);
    }
    if (app->nmatches > visible && height > PROC_HEADER_H + 20) {
        double track_y = PROC_HEADER_H + 2;
        double track_h = height - PROC_HEADER_H - 4;
        if (track_h < 10) track_h = 10;
        rounded_rect(cr, width - 7, track_y, 4, track_h, 2);
        set_color(cr, t->border, 0.6);
        cairo_fill(cr);
        double frac = (double)visible / (double)app->nmatches;
        double thumb_h = track_h * frac;
        if (thumb_h < 18) thumb_h = 18;
        double range = track_h - thumb_h;
        double pos = max_scroll > 0
                         ? range * (double)app->proc_scroll / (double)max_scroll
                         : 0;
        rounded_rect(cr, width - 7, track_y + pos, 4, thumb_h, 2);
        set_color(cr, t->accent, 0.85);
        cairo_fill(cr);
    }
    return FALSE;
}

static gboolean proc_press_cb(GtkWidget *w, GdkEventButton *ev,
                              gpointer data) {
    App *app = data;
    if (ev->type != GDK_BUTTON_PRESS) return FALSE;
    gtk_widget_grab_focus(w);
    if (ev->button == 1) {
        if (ev->y < PROC_HEADER_H) {
            int key = ev->x < COL_PID_EDGE        ? SORT_PID
                      : ev->x < COL_CPU_EDGE      ? SORT_CPU
                      : ev->x < COL_MEM_EDGE      ? SORT_MEM
                      : ev->x < COL_STATE_EDGE    ? SORT_CPU
                                                  : SORT_NAME;
            if (ev->x >= COL_STATE_EDGE - 26 && ev->x < COL_STATE_EDGE + 6)
                key = SORT_CPU;
            if (key == app->prefs.sort_key) {
                app->prefs.sort_desc = !app->prefs.sort_desc;
            } else {
                app->prefs.sort_key = key;
                app->prefs.sort_desc = key == SORT_CPU || key == SORT_MEM;
            }
            prefs_save(&app->prefs);
            if (app->have_sample) rebuild_matches(app);
            gtk_widget_queue_draw(app->proc_area);
            return TRUE;
        }
        int row = (int)((ev->y - PROC_HEADER_H) / PROC_ROW_H) + app->proc_scroll;
        if (row >= 0 && row < app->nmatches) select_row(app, row);
        return TRUE;
    }
    return FALSE;
}

static gboolean proc_scroll_cb(GtkWidget *w, GdkEventScroll *ev,
                               gpointer data) {
    (void)w;
    App *app = data;
    int delta = 0;
    if (ev->direction == GDK_SCROLL_UP) delta = -3;
    else if (ev->direction == GDK_SCROLL_DOWN) delta = 3;
    else if (ev->direction == GDK_SCROLL_SMOOTH) {
        if (ev->delta_y < 0) delta = -2;
        else if (ev->delta_y > 0) delta = 2;
    }
    if (delta == 0) return FALSE;
    int visible = proc_visible_rows(app);
    int maxs = app->nmatches - visible;
    if (maxs < 0) maxs = 0;
    app->proc_scroll += delta;
    if (app->proc_scroll > maxs) app->proc_scroll = maxs;
    if (app->proc_scroll < 0) app->proc_scroll = 0;
    gtk_widget_queue_draw(app->proc_area);
    return TRUE;
}

/* ---------- sampling + mesh ---------- */

static void update_mesh_label(App *app) {
    MonMesh mesh;
    mon_mesh_load(&mesh);
    char *summary = mon_mesh_summary(&mesh);
    char *details = mon_mesh_details(&mesh);
    if (summary && summary[0]) {
        char *line = g_strdup_printf("ATLAS  %s", summary);
        gtk_label_set_text(GTK_LABEL(app->status), line);
        gtk_widget_set_tooltip_text(app->status, details);
        g_free(line);
    } else {
        char *line = g_strdup_printf(
            "Sampling /proc every %d ms — no other ATLAS nodes running",
            app->prefs.refresh_ms);
        gtk_label_set_text(GTK_LABEL(app->status), line);
        gtk_widget_set_tooltip_text(app->status, NULL);
        g_free(line);
    }
    g_free(summary);
    g_free(details);
}

static void do_sample(App *app) {
    char err[256] = "";
    if (mon_sample(&app->state, NULL, &app->sample, err, sizeof err) != 0) {
        char *msg = g_strdup_printf("Sample failed: %s",
                                    err[0] ? err : "unknown error");
        gtk_label_set_text(GTK_LABEL(app->status), msg);
        g_free(msg);
        return;
    }
    app->have_sample = true;
    push_history(app, app->cpu_hist, app->sample.cpu_pct);
    push_history(app, app->mem_hist, app->sample.mem_pct);
    push_history(app, app->net_rx_hist, app->sample.net_rx_rate);
    push_history(app, app->net_tx_hist, app->sample.net_tx_rate);
    if (app->hist_count < HIST_LEN) app->hist_count++;
    rebuild_matches(app);
    update_cards(app);
    gtk_widget_queue_draw(app->graph_cpu);
    gtk_widget_queue_draw(app->graph_mem);
    gtk_widget_queue_draw(app->graph_net);
    gtk_widget_queue_draw(app->cores_area);
    mon_status_write(&app->sample, app->paused ? "paused" : "live");
    if (app->paused) update_mesh_label(app);
}

static gboolean timer_cb(gpointer data) {
    App *app = data;
    if (app->destroyed) return G_SOURCE_REMOVE;
    if (!app->paused) do_sample(app);
    return G_SOURCE_CONTINUE;
}

static void start_timer(App *app) {
    if (app->timer_id) {
        g_source_remove(app->timer_id);
        app->timer_id = 0;
    }
    app->timer_id = g_timeout_add((guint)app->prefs.refresh_ms, timer_cb, app);
}

static void pause_toggled(GtkToggleButton *btn, gpointer data) {
    App *app = data;
    app->paused = gtk_toggle_button_get_active(btn);
    gtk_button_set_label(GTK_BUTTON(btn), app->paused ? "Resume" : "Pause");
    if (app->paused && app->have_sample) {
        mon_status_write(&app->sample, "paused");
        gtk_label_set_text(GTK_LABEL(app->status),
                           "Paused — press Space to continue sampling");
    } else {
        update_mesh_label(app);
        do_sample(app);
    }
}

static gboolean focus_cb(GtkWidget *widget, GdkEventFocus *ev, gpointer data) {
    (void)widget;
    (void)ev;
    App *app = data;
    if (!app->paused) update_mesh_label(app);
    return FALSE;
}

/* ---------- preferences callbacks ---------- */

static void prefs_changed(App *app) {
    prefs_save(&app->prefs);
    app->theme = &themes[app->prefs.theme];
    apply_theme_css(app);
    if (app->cores_area)
        gtk_widget_set_visible(app->cores_area, app->prefs.show_cores);
    start_timer(app);
    if (app->have_sample) {
        rebuild_matches(app);
        update_cards(app);
    }
    update_mesh_label(app);
    gtk_widget_queue_draw(app->graph_cpu);
    gtk_widget_queue_draw(app->graph_mem);
    gtk_widget_queue_draw(app->graph_net);
    gtk_widget_queue_draw(app->cores_area);
    gtk_widget_queue_draw(app->proc_area);
}

static void refresh_combo_changed(GtkComboBox *combo, gpointer data) {
    App *app = data;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (!id) return;
    long v = strtol(id, NULL, 10);
    if (v != 500 && v != 1000 && v != 2000 && v != 5000) return;
    if (app->prefs.refresh_ms == (int)v) return;
    app->prefs.refresh_ms = (int)v;
    prefs_changed(app);
}

static void theme_combo_changed(GtkComboBox *combo, gpointer data) {
    App *app = data;
    const char *id = gtk_combo_box_get_active_id(combo);
    if (!id) return;
    int idx = theme_index(id);
    if (app->prefs.theme == idx) return;
    app->prefs.theme = idx;
    prefs_changed(app);
}

static void cores_check_toggled(GtkToggleButton *btn, gpointer data) {
    App *app = data;
    bool active = gtk_toggle_button_get_active(btn);
    if (app->prefs.show_cores == active) return;
    app->prefs.show_cores = active;
    prefs_changed(app);
}

static void add_pref_row(GtkWidget *box, const char *title, GtkWidget *widget) {
    GtkWidget *l = make_label(title, "mon-pref-dim", 0.0f);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), widget, FALSE, FALSE, 0);
}

static GtkWidget *build_prefs_popover(App *app) {
    GtkWidget *pop = gtk_popover_new(NULL);
    add_class(pop, "mon-pop");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_widget_set_size_request(box, 230, -1);
    GtkWidget *title = gtk_label_new("Preferences");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    GtkStyleContext *tsc = gtk_widget_get_style_context(title);
    gtk_style_context_add_class(tsc, "mon-value-small");
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 2);

    app->refresh_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->refresh_combo), "500",
                              "0.5 seconds");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->refresh_combo), "1000",
                              "1 second");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->refresh_combo), "2000",
                              "2 seconds");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->refresh_combo), "5000",
                              "5 seconds");
    char id[16];
    snprintf(id, sizeof id, "%d", app->prefs.refresh_ms);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->refresh_combo), id);
    g_signal_connect(app->refresh_combo, "changed",
                     G_CALLBACK(refresh_combo_changed), app);
    add_pref_row(box, "Refresh rate", app->refresh_combo);

    app->theme_combo = gtk_combo_box_text_new();
    for (int i = 0; i < THEME_COUNT; i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->theme_combo),
                                  themes[i].id, themes[i].name);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->theme_combo),
                                themes[app->prefs.theme].id);
    g_signal_connect(app->theme_combo, "changed",
                     G_CALLBACK(theme_combo_changed), app);
    add_pref_row(box, "HUD theme", app->theme_combo);

    app->cores_check =
        gtk_check_button_new_with_label("Show per-core panel");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->cores_check),
                                 app->prefs.show_cores);
    g_signal_connect(app->cores_check, "toggled",
                     G_CALLBACK(cores_check_toggled), app);
    gtk_box_pack_start(GTK_BOX(box), app->cores_check, FALSE, FALSE, 4);

    GtkWidget *hint = make_label(
        "Click any process column header to sort. Shortcuts: F filter, "
        "S sort, Space pause, Q quit.",
        "mon-pref-dim", 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(hint), 30);
    gtk_box_pack_start(GTK_BOX(box), hint, FALSE, FALSE, 4);
    gtk_widget_show_all(box);
    gtk_container_add(GTK_CONTAINER(pop), box);
    return pop;
}

/* ---------- filter / keys ---------- */

static void filter_changed(GtkSearchEntry *entry, gpointer data) {
    App *app = data;
    const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
    g_strlcpy(app->filter, text ? text : "", sizeof app->filter);
    if (app->have_sample) {
        rebuild_matches(app);
        update_cards(app);
    }
    gtk_widget_queue_draw(app->proc_area);
}

static void filter_stop(GtkSearchEntry *entry, gpointer data) {
    App *app = data;
    gtk_entry_set_text(GTK_ENTRY(entry), "");
    app->filter[0] = '\0';
    if (app->have_sample) {
        rebuild_matches(app);
        update_cards(app);
    }
    gtk_widget_queue_draw(app->proc_area);
    gtk_widget_grab_focus(app->proc_area);
}

static gboolean key_cb(GtkWidget *widget, GdkEventKey *ev, gpointer data) {
    App *app = data;
    (void)widget;
    if (ev->state & GDK_CONTROL_MASK) {
        if (ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_Q) {
            gtk_widget_destroy(app->window);
            return TRUE;
        }
        if (ev->keyval == GDK_KEY_f || ev->keyval == GDK_KEY_F) {
            gtk_widget_grab_focus(app->proc_filter);
            return TRUE;
        }
        return FALSE;
    }
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(app->window));
    if (focus && focus == app->proc_filter) return FALSE;
    switch (ev->keyval) {
    case GDK_KEY_space:
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->pause_btn),
                                     !app->paused);
        return TRUE;
    case GDK_KEY_f:
    case GDK_KEY_F:
    case GDK_KEY_slash:
        gtk_widget_grab_focus(app->proc_filter);
        return TRUE;
    case GDK_KEY_s:
    case GDK_KEY_S:
        if (!app->have_sample) return TRUE;
        cycle_sort(app);
        return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
        if (app->nmatches > 0) select_row(app, app->proc_selected - 1);
        return TRUE;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
        if (app->nmatches > 0) select_row(app, app->proc_selected + 1);
        return TRUE;
    case GDK_KEY_Page_Up:
        if (app->nmatches > 0)
            select_row(app, app->proc_selected - proc_visible_rows(app));
        return TRUE;
    case GDK_KEY_Page_Down:
        if (app->nmatches > 0)
            select_row(app, app->proc_selected + proc_visible_rows(app));
        return TRUE;
    case GDK_KEY_Home:
        if (app->nmatches > 0) select_row(app, 0);
        return TRUE;
    case GDK_KEY_End:
        if (app->nmatches > 0) select_row(app, app->nmatches - 1);
        return TRUE;
    case GDK_KEY_q:
    case GDK_KEY_Escape:
        gtk_widget_destroy(app->window);
        return TRUE;
    default:
        return FALSE;
    }
}

static void on_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    App *app = data;
    app->destroyed = true;
    if (app->timer_id) {
        g_source_remove(app->timer_id);
        app->timer_id = 0;
    }
    mon_status_remove();
    mon_state_destroy(&app->state);
    if (app->css) {
        g_object_unref(app->css);
        app->css = NULL;
    }
    gtk_main_quit();
}

/* ---------- cards ---------- */

static GtkWidget *make_card(const char *title, GtkWidget **value_out,
                            GtkWidget **sub_out, const char *value_class) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    add_class(box, "mon-card");
    GtkWidget *cap = make_label(title, "mon-caption", 0.0f);
    GtkWidget *val =
        make_label("—", value_class ? value_class : "mon-value", 0.0f);
    GtkWidget *sub = make_label("", "mon-sub", 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(sub), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(box), cap, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), val, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), sub, FALSE, FALSE, 0);
    *value_out = val;
    *sub_out = sub;
    return box;
}

static GtkWidget *make_meter(App *app, int kind, GtkWidget **out) {
    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 60, 9);
    gtk_widget_set_valign(area, GTK_ALIGN_END);
    app->meters[kind].app = app;
    app->meters[kind].kind = kind;
    g_signal_connect(area, "draw", G_CALLBACK(draw_meter_cb),
                     &app->meters[kind]);
    *out = area;
    return area;
}

static GtkWidget *make_graph(App *app, int kind, GtkWidget **out) {
    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 200, 158);
    gtk_widget_set_hexpand(area, TRUE);
    app->graphs[kind].app = app;
    app->graphs[kind].kind = kind;
    g_signal_connect(area, "draw", G_CALLBACK(draw_graph_cb),
                     &app->graphs[kind]);
    *out = area;
    return area;
}

int monitor_ui_run(void) {
    if (!gtk_init_check(NULL, NULL)) {
        fprintf(stderr, "atlas-monitor: could not open display\n");
        return 1;
    }
    App *app = &g_app;
    memset(app, 0, sizeof *app);
    mon_state_init(&app->state);
    prefs_load(&app->prefs);
    app->theme = &themes[app->prefs.theme];
    app->css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(app->css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    apply_theme_css(app);

    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    add_class(app->window, "mon-window");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1100, 780);
    gtk_window_set_title(GTK_WINDOW(app->window), "ATLAS Monitor");
    gtk_window_set_icon_name(GTK_WINDOW(app->window), "atlas-monitor");
    g_signal_connect(app->window, "destroy", G_CALLBACK(on_destroy), app);
    g_signal_connect(app->window, "key-press-event", G_CALLBACK(key_cb), app);
    g_signal_connect(app->window, "focus-in-event", G_CALLBACK(focus_cb), app);

    GtkWidget *header = gtk_header_bar_new();
    add_class(header, "mon-header");
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
    GtkWidget *title_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(title_box, GTK_ALIGN_CENTER);
    GtkWidget *t1 = make_label("ATLAS Monitor", "mon-title", 0.5f);
    GtkWidget *t2 = make_label("live /proc HUD", "mon-subtitle", 0.5f);
    gtk_box_pack_start(GTK_BOX(title_box), t1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(title_box), t2, FALSE, FALSE, 0);
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(header), title_box);

    app->prefs_btn = gtk_menu_button_new();
    gtk_button_set_image(
        GTK_BUTTON(app->prefs_btn),
        gtk_image_new_from_icon_name("preferences-system-symbolic",
                                     GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(app->prefs_btn, "Preferences");
    app->prefs_pop = build_prefs_popover(app);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(app->prefs_btn),
                                app->prefs_pop);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app->prefs_btn);

    app->pause_btn = gtk_toggle_button_new_with_label("Pause");
    gtk_widget_set_tooltip_text(app->pause_btn, "Pause sampling (Space)");
    g_signal_connect(app->pause_btn, "toggled", G_CALLBACK(pause_toggled), app);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app->pause_btn);
    gtk_window_set_titlebar(GTK_WINDOW(app->window), header);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(outer, 12);
    gtk_widget_set_margin_end(outer, 12);
    gtk_widget_set_margin_top(outer, 3);
    gtk_widget_set_margin_bottom(outer, 8);

    GtkWidget *cards = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(cards), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(cards), 10);
    gtk_grid_set_row_spacing(GTK_GRID(cards), 10);
    gtk_box_pack_start(GTK_BOX(outer), cards, FALSE, FALSE, 0);

    GtkWidget *card;
    card = make_card("CPU", &app->cpu_value, &app->cpu_sub, NULL);
    gtk_box_pack_start(GTK_BOX(card),
                       make_meter(app, METER_CPU, &app->cpu_meter), FALSE,
                       FALSE, 4);
    gtk_grid_attach(GTK_GRID(cards), card, 0, 0, 1, 1);
    card = make_card("MEMORY", &app->mem_value, &app->mem_sub, NULL);
    gtk_box_pack_start(GTK_BOX(card),
                       make_meter(app, METER_MEM, &app->mem_meter), FALSE,
                       FALSE, 4);
    gtk_grid_attach(GTK_GRID(cards), card, 1, 0, 1, 1);
    card = make_card("SWAP", &app->swap_value, &app->swap_sub, NULL);
    gtk_box_pack_start(GTK_BOX(card),
                       make_meter(app, METER_SWAP, &app->swap_meter), FALSE,
                       FALSE, 4);
    gtk_grid_attach(GTK_GRID(cards), card, 2, 0, 1, 1);
    card = make_card("NETWORK", &app->net_value, &app->net_sub,
                     "mon-value-small");
    gtk_grid_attach(GTK_GRID(cards), card, 0, 1, 1, 1);
    card = make_card("UPTIME", &app->uptime_value, &app->uptime_sub,
                     "mon-value-small");
    gtk_grid_attach(GTK_GRID(cards), card, 1, 1, 1, 1);
    card = make_card("PROCESSES", &app->proc_value, &app->proc_sub, NULL);
    gtk_grid_attach(GTK_GRID(cards), card, 2, 1, 1, 1);

    GtkWidget *graphs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    app->graph_cpu = make_graph(app, GRAPH_CPU, &app->graph_cpu);
    app->graph_mem = make_graph(app, GRAPH_MEM, &app->graph_mem);
    app->graph_net = make_graph(app, GRAPH_NET, &app->graph_net);
    gtk_box_pack_start(GTK_BOX(graphs), app->graph_cpu, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(graphs), app->graph_mem, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(graphs), app->graph_net, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(outer), graphs, FALSE, FALSE, 0);

    app->cores_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(app->cores_area, 200, 96);
    g_signal_connect(app->cores_area, "draw", G_CALLBACK(draw_cores_cb), app);
    gtk_box_pack_start(GTK_BOX(outer), app->cores_area, FALSE, FALSE, 0);

    GtkWidget *proc_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    add_class(proc_panel, "mon-proc-panel");
    GtkWidget *proc_head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *proc_title = make_label("PROCESSES", "mon-panel-title", 0.0f);
    gtk_widget_set_valign(proc_title, GTK_ALIGN_CENTER);
    app->proc_filter = gtk_search_entry_new();
    add_class(app->proc_filter, "mon-filter");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->proc_filter),
                                   "Filter by name, command or PID…");
    gtk_entry_set_width_chars(GTK_ENTRY(app->proc_filter), 26);
    gtk_entry_set_max_length(GTK_ENTRY(app->proc_filter), 96);
    gtk_widget_set_valign(app->proc_filter, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(app->proc_filter,
                                "Show only tracked processes matching this "
                                "text (Esc clears and returns focus)");
    g_signal_connect(app->proc_filter, "search-changed",
                     G_CALLBACK(filter_changed), app);
    g_signal_connect(app->proc_filter, "stop-search",
                     G_CALLBACK(filter_stop), app);
    gtk_box_pack_start(GTK_BOX(proc_head), proc_title, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(proc_head), app->proc_filter, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(proc_panel), proc_head, FALSE, FALSE, 0);

    app->proc_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(app->proc_area, 300, 176);
    gtk_widget_set_vexpand(app->proc_area, TRUE);
    gtk_widget_set_can_focus(app->proc_area, TRUE);
    gtk_widget_add_events(app->proc_area, GDK_BUTTON_PRESS_MASK |
                                               GDK_SCROLL_MASK |
                                               GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(app->proc_area, "draw", G_CALLBACK(draw_proc_cb), app);
    g_signal_connect(app->proc_area, "button-press-event",
                     G_CALLBACK(proc_press_cb), app);
    g_signal_connect(app->proc_area, "scroll-event",
                     G_CALLBACK(proc_scroll_cb), app);
    gtk_box_pack_start(GTK_BOX(proc_panel), app->proc_area, TRUE, TRUE, 0);

    app->proc_detail = gtk_label_new("");
    add_class(app->proc_detail, "mon-detail");
    gtk_label_set_xalign(GTK_LABEL(app->proc_detail), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(app->proc_detail), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(proc_panel), app->proc_detail, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), proc_panel, TRUE, TRUE, 0);

    app->status = gtk_label_new("Starting…");
    gtk_label_set_xalign(GTK_LABEL(app->status), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(app->status), PANGO_ELLIPSIZE_END);
    add_class(app->status, "mon-status");
    gtk_box_pack_end(GTK_BOX(outer), app->status, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(app->window), outer);
    gtk_widget_show_all(app->window);
    gtk_widget_set_visible(app->cores_area, app->prefs.show_cores);
    gtk_widget_grab_focus(app->proc_area);

    update_mesh_label(app);
    do_sample(app);
    start_timer(app);
    gtk_main();
    return 0;
}
