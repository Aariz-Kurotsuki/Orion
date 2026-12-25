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
#define PROC_ROWS 8

typedef struct {
    GtkWidget *window;
    GtkWidget *cpu_value;
    GtkWidget *cpu_sub;
    GtkWidget *mem_value;
    GtkWidget *mem_sub;
    GtkWidget *swap_value;
    GtkWidget *swap_sub;
    GtkWidget *net_value;
    GtkWidget *net_sub;
    GtkWidget *uptime_value;
    GtkWidget *uptime_sub;
    GtkWidget *proc_value;
    GtkWidget *proc_sub;
    GtkWidget *proc_grid;
    GtkWidget *proc_cells[PROC_ROWS][5];
    GtkWidget *filter_entry;
    char filter[128];
    GtkWidget *graph_cpu;
    GtkWidget *graph_mem;
    GtkWidget *cores_area;
    GtkWidget *status;
    GtkWidget *pause_btn;

    MonState state;
    MonSample sample;
    bool have_sample;
    bool paused;
    guint timer_id;
    bool destroyed;

    double cpu_hist[HIST_LEN];
    double mem_hist[HIST_LEN];
    int hist_count;
} App;

static App g_app;

static void load_css(void) {
    GtkCssProvider *css = gtk_css_provider_new();
    const char *data =
        ".caption { font-size: 8.5pt; color: #6b7280; }\n"
        ".value { font-size: 17pt; font-weight: 700; color: #111827; }\n"
        ".sub { font-size: 8.5pt; color: #4b5563; }\n"
        ".tablehead { font-size: 8.5pt; font-weight: 700; color: #6b7280; }\n"
        ".mono { font-family: monospace; font-size: 9.5pt; }\n";
    gtk_css_provider_load_from_data(css, data, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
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

static GtkWidget *make_card(GtkWidget *window, const char *title,
                            GtkWidget **value_out, GtkWidget **sub_out) {
    (void)window;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_margin_start(box, 6);
    gtk_widget_set_margin_end(box, 6);
    gtk_widget_set_margin_top(box, 4);
    gtk_widget_set_margin_bottom(box, 4);
    GtkWidget *cap = make_label(title, "caption", 0.0f);
    GtkWidget *val = make_label("—", "value", 0.0f);
    GtkWidget *sub = make_label("", "sub", 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(sub), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(box), cap, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), val, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), sub, FALSE, FALSE, 0);
    *value_out = val;
    *sub_out = sub;
    return box;
}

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

static void update_cards(App *app) {
    const MonSample *s = &app->sample;
    char a[64], b[256], c[128];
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
    snprintf(b, sizeof b, "rx %s/s · tx %s/s", rxr, txr);
    gtk_label_set_text(GTK_LABEL(app->net_value), b);
    snprintf(c, sizeof c, "total %s / %s", rxt, txt_total);
    gtk_label_set_text(GTK_LABEL(app->net_sub), c);

    format_uptime(s->uptime, a, sizeof a);
    gtk_label_set_text(GTK_LABEL(app->uptime_value), a);
    snprintf(b, sizeof b, "%llu running · %.1fs sample", s->running,
             s->interval);
    gtk_label_set_text(GTK_LABEL(app->uptime_sub), b);

    snprintf(a, sizeof a, "%llu", s->procs);
    gtk_label_set_text(GTK_LABEL(app->proc_value), a);

    char *needle = app->filter[0] ? g_utf8_casefold(app->filter, -1) : NULL;
    int matches[MON_MAX_PROCS];
    int nmatches = 0;
    for (int i = 0; i < s->ntop && i < MON_MAX_PROCS; i++) {
        if (!needle || !needle[0]) {
            matches[nmatches++] = i;
            continue;
        }
        char *folded = g_utf8_casefold(s->top[i].name, -1);
        bool hit = folded && strstr(folded, needle) != NULL;
        g_free(folded);
        if (hit) matches[nmatches++] = i;
    }
    g_free(needle);
    if (app->filter[0])
        snprintf(b, sizeof b, "%d matching", nmatches);
    else {
        int visible = nmatches < PROC_ROWS ? nmatches : PROC_ROWS;
        snprintf(b, sizeof b, "top %d of %d tracked", visible, s->ntop);
    }
    gtk_label_set_text(GTK_LABEL(app->proc_sub), b);

    for (int row = 0; row < PROC_ROWS; row++) {
        for (int col = 0; col < 5; col++) {
            const char *txt = "";
            char buf[64];
            if (row < nmatches) {
                const MonProc *p = &s->top[matches[row]];
                if (col == 0) {
                    snprintf(buf, sizeof buf, "%ld", p->pid);
                    txt = buf;
                } else if (col == 1) {
                    snprintf(buf, sizeof buf, "%.1f%%", p->cpu_pct);
                    txt = buf;
                } else if (col == 2) {
                    mon_format_bytes(p->rss_kb * 1024ULL, buf, sizeof buf);
                    txt = buf;
                } else if (col == 3) {
                    buf[0] = p->state ? p->state : '?';
                    buf[1] = '\0';
                    txt = buf;
                } else {
                    txt = p->name;
                }
            }
            gtk_label_set_text(GTK_LABEL(app->proc_cells[row][col]), txt);
        }
    }
}

static void push_history(double *hist, double value) {
    if (g_app.hist_count < HIST_LEN) {
        hist[g_app.hist_count] = value;
    } else {
        memmove(hist, hist + 1, (HIST_LEN - 1) * sizeof *hist);
        hist[HIST_LEN - 1] = value;
    }
}

static void draw_graph(GtkWidget *widget, cairo_t *cr, const double *hist,
                       int count, const char *title, double current,
                       double r, double g, double b) {
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    cairo_set_source_rgb(cr, 0.078, 0.086, 0.114);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);

    cairo_set_line_width(cr, 1.0);
    for (int i = 1; i < 4; i++) {
        double y = (double)h * i / 4.0 + 0.5;
        cairo_set_source_rgba(cr, 1, 1, 1, 0.07);
        cairo_move_to(cr, 0, y);
        cairo_line_to(cr, w, y);
        cairo_stroke(cr);
    }

    double pad_top = 24.0, pad_bottom = 8.0, pad_x = 6.0;
    double gh = h - pad_top - pad_bottom;
    if (gh < 4) gh = 4;
    if (count > 0) {
        double step = (w - pad_x * 2) / (double)(HIST_LEN - 1);
        double start_x = w - pad_x - (count - 1) * step;
        cairo_new_path(cr);
        bool started = false;
        double first_x = 0, last_x = 0;
        for (int i = 0; i < count; i++) {
            double v = hist[i];
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            double x = start_x + i * step;
            double y = pad_top + gh * (1.0 - v / 100.0);
            if (!started) {
                cairo_move_to(cr, x, y);
                first_x = x;
                started = true;
            } else {
                cairo_line_to(cr, x, y);
            }
            last_x = x;
        }
        /* Fill under the curve. */
        cairo_line_to(cr, last_x, h - pad_bottom);
        cairo_line_to(cr, first_x, h - pad_bottom);
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, r, g, b, 0.22);
        cairo_fill(cr);

        cairo_new_path(cr);
        for (int i = 0; i < count; i++) {
            double v = hist[i];
            if (v < 0) v = 0;
            if (v > 100) v = 100;
            double x = start_x + i * step;
            double y = pad_top + gh * (1.0 - v / 100.0);
            if (i == 0)
                cairo_move_to(cr, x, y);
            else
                cairo_line_to(cr, x, y);
        }
        cairo_set_source_rgb(cr, r, g, b);
        cairo_set_line_width(cr, 1.8);
        cairo_stroke(cr);
    }

    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *fd =
        pango_font_description_from_string("Sans Bold 9");
    pango_layout_set_font_description(layout, fd);
    pango_font_description_free(fd);
    char head[96];
    snprintf(head, sizeof head, "%s  %.1f%%", title, current);
    pango_layout_set_text(layout, head, -1);
    cairo_set_source_rgba(cr, 0.86, 0.88, 0.94, 0.9);
    cairo_move_to(cr, 8, 5);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

static gboolean draw_cpu_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    draw_graph(w, cr, app->cpu_hist, app->hist_count, "CPU %",
               app->have_sample ? app->sample.cpu_pct : 0.0, 0.95, 0.62, 0.72);
    return FALSE;
}

static gboolean draw_mem_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    draw_graph(w, cr, app->mem_hist, app->hist_count, "Memory %",
               app->have_sample ? app->sample.mem_pct : 0.0, 0.62, 0.78, 0.95);
    return FALSE;
}

static gboolean draw_cores_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    cairo_set_source_rgb(cr, 0.078, 0.086, 0.114);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_fill(cr);
    int ncpu = app->have_sample ? app->sample.ncpu : 0;
    if (ncpu <= 0) {
        PangoLayout *layout = pango_cairo_create_layout(cr);
        pango_layout_set_text(layout, "No per-core data", -1);
        cairo_set_source_rgba(cr, 0.8, 0.82, 0.9, 0.7);
        cairo_move_to(cr, 8, 8);
        pango_cairo_show_layout(cr, layout);
        g_object_unref(layout);
        return FALSE;
    }
    double gap = 3.0, pad = 6.0;
    double bw = ((double)width - pad * 2 - gap * (ncpu - 1)) / ncpu;
    if (bw < 2) bw = 2;
    for (int i = 0; i < ncpu && i < MON_MAX_CPUS; i++) {
        double pct = app->sample.per_cpu[i];
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        double x = pad + i * (bw + gap);
        if (x >= width) break;
        double top = 6.0, bh = height - 12.0;
        cairo_set_source_rgb(cr, 0.17, 0.19, 0.26);
        cairo_rectangle(cr, x, top, bw, bh);
        cairo_fill(cr);
        double fh = bh * pct / 100.0;
        double t = pct / 100.0;
        double r = 0.40 + 0.50 * t;
        double g = 0.72 - 0.20 * t;
        double b = 0.95 - 0.55 * t;
        cairo_set_source_rgb(cr, r, g, b);
        cairo_rectangle(cr, x, top + bh - fh, bw, fh);
        cairo_fill(cr);
    }
    return FALSE;
}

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
        gtk_label_set_text(GTK_LABEL(app->status),
                           "Sampling /proc every second — no other ATLAS "
                           "nodes running");
        gtk_widget_set_tooltip_text(app->status, NULL);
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
    push_history(app->cpu_hist, app->sample.cpu_pct);
    push_history(app->mem_hist, app->sample.mem_pct);
    if (app->hist_count < HIST_LEN) app->hist_count++;
    update_cards(app);
    gtk_widget_queue_draw(app->graph_cpu);
    gtk_widget_queue_draw(app->graph_mem);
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

static void pause_toggled(GtkToggleButton *btn, gpointer data) {
    App *app = data;
    app->paused = gtk_toggle_button_get_active(btn);
    gtk_button_set_label(GTK_BUTTON(btn), app->paused ? "Resume" : "Pause");
    if (app->paused && app->have_sample) {
        mon_status_write(&app->sample, "paused");
        gtk_label_set_text(GTK_LABEL(app->status),
                           "Paused — press Resume to continue sampling");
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

static void filter_changed(GtkSearchEntry *entry, gpointer data) {
    App *app = data;
    const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
    g_strlcpy(app->filter, text ? text : "", sizeof app->filter);
    if (app->have_sample) update_cards(app);
}

static void filter_stop(GtkSearchEntry *entry, gpointer data) {
    App *app = data;
    gtk_entry_set_text(GTK_ENTRY(entry), "");
    app->filter[0] = '\0';
    if (app->have_sample) update_cards(app);
    /* Hand keyboard focus back so Space/q/Ctrl+Q work as window shortcuts. */
    gtk_widget_grab_focus(app->cores_area);
}

static gboolean key_cb(GtkWidget *widget, GdkEventKey *ev, gpointer data) {
    App *app = data;
    (void)widget;
    if (ev->state & GDK_CONTROL_MASK) {
        if (ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_Q) {
            gtk_widget_destroy(app->window);
            return TRUE;
        }
        return FALSE;
    }
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(app->window));
    if (focus && focus == app->filter_entry) return FALSE;
    if (ev->keyval == GDK_KEY_space) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->pause_btn),
                                     !app->paused);
        return TRUE;
    }
    if (ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_Escape) {
        gtk_widget_destroy(app->window);
        return TRUE;
    }
    return FALSE;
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
    gtk_main_quit();
}

int monitor_ui_run(void) {
    if (!gtk_init_check(NULL, NULL)) {
        fprintf(stderr, "atlas-monitor: could not open display\n");
        return 1;
    }
    App *app = &g_app;
    memset(app, 0, sizeof *app);
    mon_state_init(&app->state);
    load_css();

    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 980, 660);
    gtk_window_set_title(GTK_WINDOW(app->window), "ATLAS Monitor");
    gtk_window_set_icon_name(GTK_WINDOW(app->window), "atlas-monitor");
    g_signal_connect(app->window, "destroy", G_CALLBACK(on_destroy), app);
    g_signal_connect(app->window, "key-press-event", G_CALLBACK(key_cb), app);
    g_signal_connect(app->window, "focus-in-event", G_CALLBACK(focus_cb), app);

    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(header), "ATLAS Monitor");
    app->pause_btn = gtk_toggle_button_new_with_label("Pause");
    gtk_widget_set_tooltip_text(app->pause_btn, "Pause sampling (Space)");
    g_signal_connect(app->pause_btn, "toggled", G_CALLBACK(pause_toggled), app);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app->pause_btn);
    gtk_window_set_titlebar(GTK_WINDOW(app->window), header);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(outer, 12);
    gtk_widget_set_margin_end(outer, 12);
    gtk_widget_set_margin_top(outer, 8);
    gtk_widget_set_margin_bottom(outer, 8);

    GtkWidget *cards = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(cards), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(cards), 18);
    gtk_grid_set_row_spacing(GTK_GRID(cards), 10);
    gtk_box_pack_start(GTK_BOX(outer), cards, FALSE, FALSE, 0);

    GtkWidget *card;
    card = make_card(app->window, "CPU", &app->cpu_value, &app->cpu_sub);
    gtk_grid_attach(GTK_GRID(cards), card, 0, 0, 1, 1);
    card = make_card(app->window, "MEMORY", &app->mem_value, &app->mem_sub);
    gtk_grid_attach(GTK_GRID(cards), card, 1, 0, 1, 1);
    card = make_card(app->window, "SWAP", &app->swap_value, &app->swap_sub);
    gtk_grid_attach(GTK_GRID(cards), card, 2, 0, 1, 1);
    card = make_card(app->window, "NETWORK", &app->net_value, &app->net_sub);
    gtk_grid_attach(GTK_GRID(cards), card, 0, 1, 1, 1);
    card = make_card(app->window, "UPTIME", &app->uptime_value,
                     &app->uptime_sub);
    gtk_grid_attach(GTK_GRID(cards), card, 1, 1, 1, 1);
    card = make_card(app->window, "PROCESSES", &app->proc_value,
                     &app->proc_sub);
    gtk_grid_attach(GTK_GRID(cards), card, 2, 1, 1, 1);

    GtkWidget *graphs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_top(graphs, 10);
    app->graph_cpu = gtk_drawing_area_new();
    app->graph_mem = gtk_drawing_area_new();
    gtk_widget_set_size_request(app->graph_cpu, 200, 150);
    gtk_widget_set_size_request(app->graph_mem, 200, 150);
    gtk_widget_set_hexpand(app->graph_cpu, TRUE);
    gtk_widget_set_hexpand(app->graph_mem, TRUE);
    g_signal_connect(app->graph_cpu, "draw", G_CALLBACK(draw_cpu_cb), app);
    g_signal_connect(app->graph_mem, "draw", G_CALLBACK(draw_mem_cb), app);
    gtk_box_pack_start(GTK_BOX(graphs), app->graph_cpu, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(graphs), app->graph_mem, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(outer), graphs, FALSE, FALSE, 0);

    app->cores_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(app->cores_area, 200, 52);
    gtk_widget_set_margin_top(app->cores_area, 10);
    g_signal_connect(app->cores_area, "draw", G_CALLBACK(draw_cores_cb), app);
    gtk_box_pack_start(GTK_BOX(outer), app->cores_area, FALSE, FALSE, 0);

    GtkWidget *proc_head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_top(proc_head, 12);
    GtkWidget *proc_title = make_label("TOP PROCESSES", "tablehead", 0.0f);
    gtk_widget_set_valign(proc_title, GTK_ALIGN_CENTER);
    app->filter_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->filter_entry),
                                   "Filter processes…");
    gtk_entry_set_width_chars(GTK_ENTRY(app->filter_entry), 24);
    gtk_entry_set_max_length(GTK_ENTRY(app->filter_entry), 96);
    gtk_widget_set_valign(app->filter_entry, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(app->filter_entry,
                                "Show only tracked processes whose name "
                                "contains this text (Esc clears and returns "
                                "to the window shortcuts)");
    g_signal_connect(app->filter_entry, "search-changed",
                     G_CALLBACK(filter_changed), app);
    g_signal_connect(app->filter_entry, "stop-search",
                     G_CALLBACK(filter_stop), app);
    gtk_box_pack_start(GTK_BOX(proc_head), proc_title, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(proc_head), app->filter_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), proc_head, FALSE, FALSE, 0);

    app->proc_grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(app->proc_grid), 16);
    gtk_grid_set_row_spacing(GTK_GRID(app->proc_grid), 2);
    gtk_widget_set_margin_top(app->proc_grid, 4);
    const char *heads[5] = {"PID", "CPU%", "RSS", "S", "NAME"};
    for (int col = 0; col < 5; col++) {
        GtkWidget *h = make_label(heads[col], "tablehead",
                                  col == 4 ? 0.0f : 1.0f);
        gtk_widget_set_hexpand(h, col == 4);
        gtk_grid_attach(GTK_GRID(app->proc_grid), h, col, 0, 1, 1);
    }
    for (int row = 0; row < PROC_ROWS; row++) {
        for (int col = 0; col < 5; col++) {
            GtkWidget *l = make_label("", "mono", col == 4 ? 0.0f : 1.0f);
            gtk_label_set_ellipsize(GTK_LABEL(l),
                                    col == 4 ? PANGO_ELLIPSIZE_END
                                             : PANGO_ELLIPSIZE_NONE);
            gtk_widget_set_hexpand(l, col == 4);
            gtk_grid_attach(GTK_GRID(app->proc_grid), l, col, row + 1, 1, 1);
            app->proc_cells[row][col] = l;
        }
    }
    gtk_box_pack_start(GTK_BOX(outer), app->proc_grid, FALSE, FALSE, 0);

    app->status = gtk_label_new("Starting…");
    gtk_label_set_xalign(GTK_LABEL(app->status), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(app->status), PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_top(app->status, 12);
    add_class(app->status, "caption");
    gtk_box_pack_end(GTK_BOX(outer), app->status, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(app->window), outer);
    gtk_widget_show_all(app->window);
    /* Keep initial keyboard focus off the filter entry so Space/q/Ctrl+Q keep
     * working as window shortcuts until the user clicks into the field. */
    gtk_widget_set_can_focus(app->cores_area, TRUE);
    gtk_widget_grab_focus(app->cores_area);

    update_mesh_label(app);
    do_sample(app);
    app->timer_id = g_timeout_add(1000, timer_cb, app);
    gtk_main();
    return 0;
}
