#include "ui/monitor_ui.h"

#ifndef MON_VERSION
#define MON_VERSION "0.5.0"
#endif

#include "core/mesh.h"
#include "core/monitor.h"
#include "core/status.h"
#include "core/util.h"

#include <errno.h>
#include <gtk/gtk.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#endif

#define HIST_LEN 120
#define MON_PI 3.14159265358979323846
#define PROC_HEADER_H 40.0
#define PROC_ROW_H 30.0
#define GROUP_ROW_H 28.0
#define PROC_PAD_TOP 3.0
#define PROC_PAD_BOTTOM 6.0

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
    /* Main canvases stay pure black or white. The accent variants change
     * only the fading accent (selection, heat cells, graphs, logo), never
     * the canvas or text. */
    {"black", "Black",
     "#050505", "#0d0d0d", "#141414", "#2a2a2a", "#f5f5f5", "#8c8c8c",
     "#ffffff", "#b8b8b8", "#ffffff", "#9a9a9a"},
    {"black-blue", "Black · Blue",
     "#050505", "#0d0d0d", "#141414", "#2a2a2a", "#f5f5f5", "#8c8c8c",
     "#60a5fa", "#38bdf8", "#7dd3fc", "#60a5fa"},
    {"black-gold", "Black · Gold",
     "#050505", "#0d0d0d", "#141414", "#2a2a2a", "#f5f5f5", "#8c8c8c",
     "#fbbf24", "#f59e0b", "#fcd34d", "#f59e0b"},
    {"black-rose", "Black · Rose",
     "#050505", "#0d0d0d", "#141414", "#2a2a2a", "#f5f5f5", "#8c8c8c",
     "#f472b6", "#fb7185", "#fda4af", "#fb7185"},
    {"white", "White",
     "#f0f0f0", "#ffffff", "#ffffff", "#d4d4d4", "#101010", "#6a6a6a",
     "#101010", "#4a4a4a", "#101010", "#777777"},
    {"white-blue", "White · Blue",
     "#f0f0f0", "#ffffff", "#ffffff", "#d4d4d4", "#101010", "#6a6a6a",
     "#2563eb", "#0284c7", "#1d4ed8", "#0ea5e9"},
    {"white-gold", "White · Gold",
     "#f0f0f0", "#ffffff", "#ffffff", "#d4d4d4", "#101010", "#6a6a6a",
     "#b45309", "#ca8a04", "#a16207", "#d97706"},
    {"white-rose", "White · Rose",
     "#f0f0f0", "#ffffff", "#ffffff", "#d4d4d4", "#101010", "#6a6a6a",
     "#db2777", "#e11d48", "#be185d", "#f43f5e"},
};
#define THEME_COUNT ((int)(sizeof themes / sizeof themes[0]))

/* Process sort keys (also stored in the config file). */
enum { SORT_CPU = 0, SORT_MEM, SORT_PID, SORT_NAME, SORT_STATUS, SORT_COUNT };
static const char *sort_ids[SORT_COUNT] = {"cpu", "mem", "pid", "name",
                                           "status"};

enum { PAGE_PROC = 0, PAGE_PERF };
enum { RES_CPU = 0, RES_MEM, RES_SWAP, RES_NET, RES_COUNT };
static const char *res_names[RES_COUNT] = {"CPU", "Memory", "Swap", "Network"};

/* Row kinds in the process table (group headers or a process row). */
enum { ROW_GROUP_APPS = 1, ROW_GROUP_BG = 2, ROW_PROC = 3 };

typedef struct {
    int kind;
    int top_idx;
    int count;
} ProcRow;

typedef struct {
    int refresh_ms;
    int theme;
    int sort_key;
    bool sort_desc;
    bool show_cores;
    int header_transparency;  /* percent 0..80, default 30 */
    bool header_blur;
    int sidebar_transparency; /* percent 0..80, default 30 */
    bool sidebar_blur;
} Prefs;

typedef struct App App;

struct App {
    GtkWidget *window;
    GtkWidget *header;
    GtkWidget *logo_area;
    GtkWidget *live_pill;
    GtkWidget *search_entry;
    GtkWidget *title_stack;
    GtkWidget *page_title_label;
    GtkWidget *pause_btn;
    GtkWidget *prefs_btn;
    GtkWidget *prefs_pop;
    GtkWidget *refresh_combo;
    GtkWidget *theme_combo;
    GtkWidget *cores_check;
    GtkWidget *header_tr_scale;
    GtkWidget *header_tr_value;
    GtkWidget *header_blur_check;
    GtkWidget *sidebar_tr_scale;
    GtkWidget *sidebar_tr_value;
    GtkWidget *sidebar_blur_check;
    GtkWidget *sidebar;
    GtkWidget *content;
    GtkWidget *stack;
    GtkWidget *nav_proc;
    GtkWidget *nav_perf;
    GtkWidget *proc_area;
    GtkWidget *perf_area;
    GtkWidget *detail_label;
    GtkWidget *end_btn;
    GtkWidget *side_stats;
    GtkWidget *mesh_label;
    GtkWidget *status_label;
    GtkCssProvider *css;

    Prefs prefs;
    const UiTheme *theme;

    MonState state;
    MonSample sample;
    bool have_sample;
    bool paused;
    guint timer_id;
    guint resample_id;
    guint first_id;
    guint sample_count;
    bool destroyed;

    double cpu_hist[HIST_LEN];
    double mem_hist[HIST_LEN];
    double swap_hist[HIST_LEN];
    double net_rx_hist[HIST_LEN];
    double net_tx_hist[HIST_LEN];
    int hist_count;

    int page;
    int perf_res;
    GdkRectangle perf_tiles[RES_COUNT];
    bool perf_tiles_valid;

    bool glass;                  /* compositor + RGBA visual available */
    bool blur_region_set;        /* blur hint property currently set */
    GHashTable *icon_cache;      /* process name -> GdkPixbuf* (or sentinel) */
    GdkPixbuf *res_icons[RES_COUNT];
    int hover_row;
    int hover_col;
    int hover_tile;

    char filter[128];
    ProcRow rows[MON_MAX_PROCS * 2 + 4];
    int nrows;
    int nmatches;
    int shown_apps;
    int shown_bg;
    bool collapse_apps;
    bool collapse_bg;
    int sel_row;
    long selected_pid;
    double scroll_px;
    double max_cpu;
    double max_rss;

    char last_error[200];
    char detail_msg[240];
};

static App g_app;

/* ---------- small Cairo / Pango helpers ---------- */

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

static void hex_rgba(const char *hex, double alpha, char *out, size_t outsz) {
    double r = 0.8, g = 0.8, b = 0.8;
    parse_hex(hex, &r, &g, &b);
    snprintf(out, outsz, "rgba(%d,%d,%d,%.2f)", (int)(r * 255.0 + 0.5),
             (int)(g * 255.0 + 0.5), (int)(b * 255.0 + 0.5), alpha);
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

/* Text rendering is the hot path of every redraw, so a single PangoLayout is
 * reused per Cairo target and the handful of font descriptions are cached
 * instead of being parsed for every string. This keeps refreshes and hover
 * redraws cheap. */
#define TEXT_FONT_CACHE 24
static PangoLayout *g_text_layout = NULL;
static cairo_t *g_text_layout_cr = NULL;
static PangoFontDescription *g_text_fonts[TEXT_FONT_CACHE];
static char g_text_font_names[TEXT_FONT_CACHE][32];
static int g_text_font_count = 0;

static void text_render_begin(cairo_t *cr) {
    if (g_text_layout && g_text_layout_cr == cr) return;
    if (g_text_layout) {
        g_object_unref(g_text_layout);
        g_text_layout = NULL;
    }
    g_text_layout = pango_cairo_create_layout(cr);
    g_text_layout_cr = cr;
}

static PangoLayout *text_layout_for(cairo_t *cr, const char *font) {
    if (!g_text_layout || g_text_layout_cr != cr) {
        if (g_text_layout) {
            g_object_unref(g_text_layout);
            g_text_layout = NULL;
        }
        g_text_layout = pango_cairo_create_layout(cr);
        g_text_layout_cr = cr;
    }
    PangoFontDescription *fd = NULL;
    for (int i = 0; i < g_text_font_count; i++) {
        if (strcmp(g_text_font_names[i], font) == 0) {
            fd = g_text_fonts[i];
            break;
        }
    }
    if (!fd) {
        fd = pango_font_description_from_string(font);
        if (g_text_font_count < TEXT_FONT_CACHE) {
            g_text_fonts[g_text_font_count] = fd;
            g_strlcpy(g_text_font_names[g_text_font_count], font, 32);
            g_text_font_count++;
        } else {
            /* Cache full: Pango copies the description, so apply and free. */
            pango_layout_set_font_description(g_text_layout, fd);
            pango_font_description_free(fd);
            return g_text_layout;
        }
    }
    pango_layout_set_font_description(g_text_layout, fd);
    return g_text_layout;
}

static void draw_text(cairo_t *cr, double x, double y, const char *font,
                      const char *color, double alpha, const char *text,
                      bool right_align) {
    if (!text || !text[0]) return;
    PangoLayout *layout = text_layout_for(cr, font);
    pango_layout_set_width(layout, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_text(layout, text, -1);
    if (right_align) {
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(layout, &tw, &th);
        x -= tw;
    }
    set_color(cr, color, alpha);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
}

static void draw_text_ellipsized(cairo_t *cr, double x, double y, double maxw,
                                 const char *font, const char *color,
                                 double alpha, const char *text) {
    if (!text || !text[0] || maxw < 8) return;
    PangoLayout *layout = text_layout_for(cr, font);
    pango_layout_set_width(layout, (int)(maxw * PANGO_SCALE));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_text(layout, text, -1);
    set_color(cr, color, alpha);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, layout);
}

static void draw_text_centered(cairo_t *cr, double x, double y, double w,
                               double h, const char *font, const char *color,
                               double alpha, const char *text) {
    if (!text || !text[0]) return;
    PangoLayout *layout = text_layout_for(cr, font);
    pango_layout_set_width(layout, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_text(layout, text, -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    set_color(cr, color, alpha);
    cairo_move_to(cr, x + (w - tw) / 2.0, y + (h - th) / 2.0);
    pango_cairo_show_layout(cr, layout);
}

static double text_width(cairo_t *cr, const char *font, const char *text) {
    PangoLayout *layout = text_layout_for(cr, font);
    pango_layout_set_width(layout, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_text(layout, text ? text : "", -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    return (double)tw;
}

/* Process-name -> icon-theme name hints. Real icons are drawn where the
 * icon theme has one; processes without an icon get a neutral monogram. */
static const char *icon_alias(const char *name) {
    static const struct {
        const char *proc;
        const char *icon;
    } map[] = {
        {"bash", "utilities-terminal"}, {"zsh", "utilities-terminal"},
        {"fish", "utilities-terminal"}, {"sh", "utilities-terminal"},
        {"dash", "utilities-terminal"}, {"kitty", "utilities-terminal"},
        {"alacritty", "utilities-terminal"}, {"foot", "utilities-terminal"},
        {"wezterm", "org.wezfurlong.wezterm"},
        {"wezterm-gui", "org.wezfurlong.wezterm"},
        {"gnome-terminal", "org.gnome.Terminal"},
        {"gnome-terminal-server", "org.gnome.Terminal"},
        {"konsole", "utilities-terminal"}, {"xterm", "utilities-terminal"},
        {"firefox", "firefox"}, {"firefox-esr", "firefox"},
        {"librewolf", "librewolf"}, {"brave", "brave-browser"},
        {"brave-browser", "brave-browser"},
        {"google-chrome", "google-chrome"}, {"chrome", "google-chrome"},
        {"chromium", "chromium"}, {"chromium-browser", "chromium"},
        {"code", "code"}, {"code-oss", "code"}, {"codium", "vscodium"},
        {"claude", "application-x-executable"},
        {"nautilus", "system-file-manager"},
        {"thunar", "system-file-manager"},
        {"pcmanfm", "system-file-manager"}, {"dolphin", "system-file-manager"},
        {"vlc", "vlc"}, {"mpv", "multimedia-video-player"},
        {"gimp", "gimp"}, {"inkscape", "inkscape"},
        {"blender", "blender"}, {"krita", "krita"},
        {"obs", "obs"}, {"obs-studio", "obs"},
        {"telegram", "telegram"}, {"telegram-desktop", "telegram"},
        {"discord", "discord"}, {"spotify", "spotify"}, {"steam", "steam"},
        {"zoom", "zoom"}, {"feh", "image-x-generic"},
        {"eog", "image-x-generic"}, {"imv", "image-x-generic"},
        {"swaybg", "image-x-generic"}, {"mpd", "audio-x-generic"},
        {"ncmpcpp", "audio-x-generic"}, {"pavucontrol", "multimedia-volume-control"},
        {"atlas-monitor", "utilities-system-monitor"},
        {"atlas-disk", "drive-harddisk"},
        {"atlas-edit", "accessories-text-editor"},
        {"atex", "utilities-terminal"}, {"atex-ui", "utilities-terminal"},
        {"atlas-terminal", "utilities-terminal"},
        {"atfind", "system-search"},
        {"mako", "preferences-system-notifications"},
        {"waybar", "preferences-desktop"},
        {"polkit-gnome-authentication-agent-1", "dialog-password"},
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (name && g_ascii_strcasecmp(name, map[i].proc) == 0)
            return map[i].icon;
    return NULL;
}

static GdkPixbuf *get_proc_icon(App *app, const char *name) {
    if (!app->icon_cache || !name || !name[0]) return NULL;
    GdkPixbuf *cached = g_hash_table_lookup(app->icon_cache, name);
    if (cached) return cached == GINT_TO_POINTER(1) ? NULL : cached;
    GtkIconTheme *it = gtk_icon_theme_get_default();
    GdkPixbuf *pb = NULL;
    const char *icon = icon_alias(name);
    if (icon && gtk_icon_theme_has_icon(it, icon))
        pb = gtk_icon_theme_load_icon(it, icon, 18, GTK_ICON_LOOKUP_FORCE_SIZE,
                                      NULL);
    if (!pb) {
        char *lower = g_ascii_strdown(name, -1);
        if (lower && gtk_icon_theme_has_icon(it, lower))
            pb = gtk_icon_theme_load_icon(it, lower, 18,
                                          GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
        g_free(lower);
    }
    if (!pb && gtk_icon_theme_has_icon(it, name))
        pb = gtk_icon_theme_load_icon(it, name, 18, GTK_ICON_LOOKUP_FORCE_SIZE,
                                      NULL);
    if (pb)
        g_hash_table_insert(app->icon_cache, g_strdup(name), pb);
    else
        g_hash_table_insert(app->icon_cache, g_strdup(name), GINT_TO_POINTER(1));
    return pb;
}

static void icon_cache_value_free(gpointer value) {
    if (value && value != GINT_TO_POINTER(1)) g_object_unref(value);
}

static void load_theme_icons(App *app) {
    static const char *res_icon_names[RES_COUNT] = {
        "utilities-system-monitor-symbolic", "drive-harddisk-symbolic",
        "drive-removable-media-symbolic", "network-transmit-receive-symbolic"};
    GtkIconTheme *it = gtk_icon_theme_get_default();
    GdkRGBA fg;
    gdk_rgba_parse(&fg, app->theme->text);
    for (int i = 0; i < RES_COUNT; i++) {
        if (app->res_icons[i]) g_object_unref(app->res_icons[i]);
        app->res_icons[i] = NULL;
        GtkIconInfo *info = gtk_icon_theme_lookup_icon(
            it, res_icon_names[i], 16, GTK_ICON_LOOKUP_FORCE_SIZE);
        if (!info) continue;
        gboolean was_symbolic = FALSE;
        app->res_icons[i] = gtk_icon_info_load_symbolic(
            info, &fg, &fg, &fg, &fg, &was_symbolic, NULL);
        g_object_unref(info);
    }
}

static void draw_pixbuf_centered(cairo_t *cr, GdkPixbuf *pb, double x,
                                 double y, double w, double h) {
    if (!pb) return;
    int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb);
    double dx = x + (w - pw) / 2.0, dy = y + (h - ph) / 2.0;
    gdk_cairo_set_source_pixbuf(cr, pb, dx, dy);
    cairo_paint(cr);
}

static void format_uptime(double seconds, char *out, size_t outsz) {
    if (!out || outsz == 0) return;
    if (seconds < 0) seconds = 0;
    unsigned long long s = (unsigned long long)seconds;
    unsigned long long days = s / 86400;
    unsigned long long hours = (s % 86400) / 3600;
    unsigned long long mins = (s % 3600) / 60;
    char tmp[64];
    if (days > 0)
        snprintf(tmp, sizeof tmp, "%llud %lluh %llum", days, hours, mins);
    else if (hours > 0)
        snprintf(tmp, sizeof tmp, "%lluh %llum", hours, mins);
    else
        snprintf(tmp, sizeof tmp, "%llum", mins);
    g_strlcpy(out, tmp, outsz);
}

static void format_rate(double bytes, char *out, size_t outsz) {
    if (!out || outsz == 0) return;
    char b[32], tmp[40];
    if (bytes < 0) bytes = 0;
    mon_format_bytes((unsigned long long)bytes, b, sizeof b);
    snprintf(tmp, sizeof tmp, "%s/s", b);
    g_strlcpy(out, tmp, outsz);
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
        /* Old 0.4.0-style ids and older theme names. */
        if (strcmp(id, "ice") == 0) return 5;
        if (strcmp(id, "blue") == 0 || strcmp(id, "aurora") == 0) return 1;
        if (strcmp(id, "gold") == 0 || strcmp(id, "amber") == 0) return 2;
        if (strcmp(id, "rose") == 0) return 3;
    }
    return 0;
}

static int clamp_transparency(long v) {
    if (v < 0) return 0;
    if (v > 80) return 80;
    return (int)v;
}

static void prefs_defaults(Prefs *pr) {
    pr->refresh_ms = 2000;
    pr->theme = 0;
    pr->sort_key = SORT_CPU;
    pr->sort_desc = true;
    pr->show_cores = true;
    pr->header_transparency = 30;
    pr->header_blur = true;
    pr->sidebar_transparency = 30;
    pr->sidebar_blur = true;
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
            for (int i = 0; i < SORT_COUNT; i++)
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
        } else if (strcmp(key, "header_transparency") == 0) {
            pr->header_transparency = clamp_transparency(strtol(val, NULL, 10));
        } else if (strcmp(key, "header_blur") == 0) {
            if (strcmp(val, "true") == 0 || strcmp(val, "1") == 0)
                pr->header_blur = true;
            else if (strcmp(val, "false") == 0 || strcmp(val, "0") == 0)
                pr->header_blur = false;
        } else if (strcmp(key, "sidebar_transparency") == 0) {
            pr->sidebar_transparency =
                clamp_transparency(strtol(val, NULL, 10));
        } else if (strcmp(key, "sidebar_blur") == 0) {
            if (strcmp(val, "true") == 0 || strcmp(val, "1") == 0)
                pr->sidebar_blur = true;
            else if (strcmp(val, "false") == 0 || strcmp(val, "0") == 0)
                pr->sidebar_blur = false;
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
        "refresh_ms=%d\ntheme=%s\nsort=%s\nsort_desc=%s\nshow_cores=%s\n"
        "header_transparency=%d\nheader_blur=%s\n"
        "sidebar_transparency=%d\nsidebar_blur=%s\n",
        pr->refresh_ms, themes[pr->theme].id, sort_ids[pr->sort_key],
        pr->sort_desc ? "true" : "false", pr->show_cores ? "true" : "false",
        pr->header_transparency, pr->header_blur ? "true" : "false",
        pr->sidebar_transparency, pr->sidebar_blur ? "true" : "false");
    g_file_set_contents(path, data, -1, NULL);
    g_free(data);
    g_free(path);
}

/* ---------- CSS ---------- */

static void add_class(GtkWidget *w, const char *cls) {
    gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
}

static GtkWidget *make_label(const char *text, const char *cls, float xalign) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), xalign);
    if (cls) add_class(l, cls);
    return l;
}

static void apply_theme_css(App *app) {
    const UiTheme *t = app->theme;
    load_theme_icons(app);
    char accent_soft[48], accent2_soft[48], accent_line[48], card_hover[48];
    char good_soft[48], warn_soft[48], danger_soft[48], danger_line[48];
    char bg_faint[48], panel_hover[48], border_soft[48];
    hex_rgba(t->accent, 0.16, accent_soft, sizeof accent_soft);
    hex_rgba(t->accent, 0.07, accent_line, sizeof accent_line);
    hex_rgba(t->accent2, 0.18, accent2_soft, sizeof accent2_soft);
    hex_rgba(t->good, 0.16, good_soft, sizeof good_soft);
    hex_rgba(t->warn, 0.16, warn_soft, sizeof warn_soft);
    hex_rgba(t->border, 0.45, card_hover, sizeof card_hover);
    hex_rgba(t->text, 0.10, danger_soft, sizeof danger_soft);
    hex_rgba(t->text, 0.45, danger_line, sizeof danger_line);
    hex_rgba(t->bg, 0.35, bg_faint, sizeof bg_faint);
    hex_rgba(t->panel, 1.0, panel_hover, sizeof panel_hover);
    hex_rgba(t->border, 0.6, border_soft, sizeof border_soft);
    /* Frosted glass: only the top bar and the sidebar become translucent
     * when a compositor + RGBA visual are available. The window background
     * is fully transparent in that case and the content area paints its own
     * opaque background, so the file/page content never shows the desktop.
     * Without a compositor everything stays opaque. */
    bool hdr_glass = app->glass && app->prefs.header_transparency > 0;
    bool side_glass = app->glass && app->prefs.sidebar_transparency > 0;
    double hdr_base = 1.0 - app->prefs.header_transparency / 100.0;
    double side_base = 1.0 - app->prefs.sidebar_transparency / 100.0;
    if (hdr_base < 0.2) hdr_base = 0.2;
    if (side_base < 0.2) side_base = 0.2;
    double hdr_bottom = hdr_base - 0.14;
    if (hdr_bottom < 0.2) hdr_bottom = 0.2;
    char win_bg[48], hdr_a[48], hdr_b[48], side_a[48], side_b[48];
    char content_bg[48];
    hex_rgba(t->bg, (hdr_glass || side_glass) ? 0.0 : 1.0, win_bg,
             sizeof win_bg);
    hex_rgba(t->panel, hdr_glass ? hdr_base : 1.0, hdr_a, sizeof hdr_a);
    hex_rgba(t->bg, hdr_glass ? hdr_bottom : 1.0, hdr_b, sizeof hdr_b);
    hex_rgba(t->panel, side_glass ? side_base : 1.0, side_a, sizeof side_a);
    hex_rgba(t->bg, side_glass ? side_base : 1.0, side_b, sizeof side_b);
    hex_rgba(t->bg, 1.0, content_bg, sizeof content_bg);

    char pop_bg[48];
    hex_rgba(t->panel, 1.0, pop_bg, sizeof pop_bg);
    GString *s = g_string_new(NULL);
    g_string_append_printf(s,
        "window.mon-window { background-color: %s; color: %s; }\n"
        "window.mon-window.background { background-color: %s; }\n"
        ".mon-content { background-color: %s; background-image: none; }\n",
        win_bg, t->text, win_bg, content_bg);
    g_string_append_printf(s,
        "headerbar.mon-header { background-image: linear-gradient(to bottom, %s, %s);"
        " background-color: %s; color: %s; border-bottom: 1px solid %s;"
        " box-shadow: none; min-height: 52px; padding: 0 10px; }\n",
        hdr_a, hdr_b, hdr_a, t->text, border_soft);
    g_string_append_printf(s,
        "headerbar.mon-header windowcontrols button { background: none;"
        " border: none; box-shadow: none; min-height: 0; min-width: 0;"
        " padding: 4px; color: %s; }\n", t->dim);
    g_string_append_printf(s,
        ".mon-brand { font-weight: 800; font-size: 11pt; color: %s; }\n"
        ".mon-brand-sub { font-size: 8pt; color: %s; }\n",
        t->text, t->dim);
    g_string_append_printf(s,
        ".mon-live { font-size: 7.5pt; font-weight: 700; color: %s;"
        " background-color: %s; border-radius: 9px; padding: 3px 9px; }\n",
        t->good, good_soft);
    g_string_append_printf(s,
        ".mon-live.mon-live-paused { color: %s; background-color: %s; }\n",
        t->warn, warn_soft);
    g_string_append_printf(s,
        "entry.mon-search { background-image: none; background-color: %s;"
        " color: %s; border: 1px solid %s; border-radius: 10px;"
        " padding: 5px 10px; box-shadow: none; min-height: 0;"
        " caret-color: %s; }\n"
        "entry.mon-search:focus { border-color: %s; background-color: %s; }\n",
        t->bg, t->text, t->border, t->accent, t->accent, t->panel);
    g_string_append_printf(s,
        ".mon-page-pill { font-size: 8.5pt; font-weight: 700; color: %s;"
        " background-color: %s; border-radius: 9px; padding: 4px 14px; }\n",
        t->dim, bg_faint);
    g_string_append_printf(s,
        "button.mon-btn { background-image: none; background-color: %s;"
        " color: %s; border: 1px solid %s; border-radius: 9px;"
        " box-shadow: none; padding: 5px 12px; min-height: 0; min-width: 0;"
        " font-weight: 600; }\n"
        "button.mon-btn:hover { background-color: %s; border-color: %s; }\n"
        "button.mon-btn:checked { background-color: %s; color: %s;"
        " border-color: %s; }\n",
        t->card, t->text, t->border, t->panel, t->accent, accent_soft,
        t->accent, t->accent);
    g_string_append_printf(s,
        "popover.mon-pop, popover.mon-pop.background { background-color: %s;"
        " color: %s; border: 1px solid %s; border-radius: 12px;"
        " box-shadow: none; }\n"
        "popover.mon-pop contents { background-color: %s;"
        " border-radius: 12px; }\n"
        "popover.mon-pop .mon-pop-panel { background-color: %s;"
        " border-radius: 12px; }\n"
        "popover.mon-pop label { color: %s; }\n"
        "popover.mon-pop .mon-pref-dim { color: %s; font-size: 8.5pt; }\n"
        "popover.mon-pop .mon-pref-title { font-weight: 700; font-size: 11pt; }\n",
        pop_bg, t->text, t->border, pop_bg, pop_bg, t->text, t->dim);
    g_string_append_printf(s,
        "popover.mon-pop combobox button { background-image: none;"
        " background-color: %s; color: %s; border: 1px solid %s;"
        " border-radius: 7px; box-shadow: none; min-height: 0;"
        " padding: 4px 8px; }\n"
        "popover.mon-pop combobox arrow { color: %s; }\n"
        "popover.mon-pop checkbutton { color: %s; }\n",
        t->card, t->text, t->border, t->dim, t->text);
    g_string_append_printf(s,
        "menu, .menu { background-color: %s; color: %s; border: 1px solid %s;"
        " border-radius: 8px; padding: 4px; }\n"
        "menu menuitem { color: %s; padding: 5px 10px; border-radius: 6px; }\n"
        "menu menuitem:hover { background-color: %s; color: %s; }\n"
        "menu menuitem:disabled { color: %s; }\n",
        pop_bg, t->text, t->border, t->text, accent_soft, t->accent, t->dim);
    g_string_append_printf(s,
        ".mon-sidebar { background-color: %s; border-right: 1px solid %s;"
        " background-image: linear-gradient(to bottom, %s, %s); }\n"
        "popover.mon-pop scale trough { background-color: %s;"
        " border-radius: 6px; min-height: 4px; }\n"
        "popover.mon-pop scale highlight { background-color: %s;"
        " border-radius: 6px; }\n"
        "popover.mon-pop scale slider { background-color: %s;"
        " border: 1px solid %s; border-radius: 999px; min-width: 12px;"
        " min-height: 12px; margin: -5px; box-shadow: none; }\n"
        ".mon-side-caption { font-size: 7.5pt; font-weight: 700; color: %s; }\n"
        ".mon-side-stats { font-family: monospace; font-size: 8.5pt; color: %s; }\n"
        ".mon-side-small { font-size: 8.5pt; color: %s; }\n"
        ".mon-side-dim { font-size: 8pt; color: %s; }\n"
        "button.mon-settings { background-image: none; background-color: transparent;"
        " color: %s; border: 1px solid transparent; border-radius: 10px;"
        " box-shadow: none; padding: 8px 10px; min-height: 0; font-weight: 600; }\n"
        "button.mon-settings:hover { background-color: %s; color: %s; }\n"
        "button.mon-settings image { color: %s; }\n",
        side_a, border_soft, side_a, side_b, bg_faint, t->accent, t->accent,
        t->border, t->dim, t->text, t->dim, t->dim, t->dim, card_hover,
        t->text, t->dim);
    g_string_append_printf(s,
        "button.mon-nav { background-image: none; background-color: transparent;"
        " color: %s; border: 1px solid transparent; border-radius: 10px;"
        " box-shadow: none; padding: 8px 10px; min-height: 0;"
        " font-weight: 600; }\n"
        "button.mon-nav:hover { background-color: %s; color: %s; }\n"
        "button.mon-nav.active { background-color: %s; color: %s;"
        " border-color: %s; }\n"
        "button.mon-nav.active image { color: %s; }\n",
        t->dim, card_hover, t->text, accent_soft, t->accent, accent_line,
        t->accent);
    g_string_append_printf(s,
        ".mon-sep { background-color: %s; min-height: 1px; }\n"
        ".mon-detail { font-family: monospace; font-size: 8.5pt; color: %s; }\n"
        ".mon-detail-strong { font-size: 9.5pt; font-weight: 700; color: %s; }\n"
        "button.mon-danger { background-image: none; background-color: %s;"
        " color: %s; border: 1px solid %s; border-radius: 9px;"
        " box-shadow: none; padding: 6px 16px; min-height: 0;"
        " font-weight: 700; }\n"
        "button.mon-danger:hover { background-color: %s; }\n"
        "button.mon-danger:disabled { opacity: 0.35; }\n",
        t->border, t->dim, t->text, danger_soft, danger_line, t->text,
        danger_soft);
    g_string_append_printf(s,
        ".mon-dialog, .mon-dialog.background, .mon-dialog .dialog-vbox {"
        " background-color: %s; color: %s; }\n"
        ".mon-dialog label { color: %s; }\n"
        ".mon-dialog button { background-image: none; background-color: %s;"
        " color: %s; border: 1px solid %s; border-radius: 8px;"
        " box-shadow: none; padding: 6px 16px; min-height: 0;"
        " font-weight: 600; }\n"
        ".mon-dialog button:hover { background-color: %s; border-color: %s; }\n"
        ".mon-dialog button.mon-danger { background-color: %s; color: %s;"
        " border-color: %s; }\n"
        ".mon-dialog button.mon-danger:hover { background-color: %s; }\n",
        t->panel, t->text, t->text, t->card, t->text, t->border, t->panel,
        t->accent, danger_soft, danger_line, t->text, danger_soft);
    const char *dump = getenv("ATLAS_MONITOR_DUMP_CSS");
    if (dump && dump[0]) {
        FILE *f = fopen(dump, "w");
        if (f) {
            fputs(s->str, f);
            fclose(f);
        }
    }
    GError *css_err = NULL;
    if (!gtk_css_provider_load_from_data(app->css, s->str, -1, &css_err)) {
        fprintf(stderr, "atlas-monitor: CSS warning: %s\n",
                css_err ? css_err->message : "unknown");
        if (css_err) g_error_free(css_err);
    }
    g_string_free(s, TRUE);
}

/* Ask a compositor to blur only the header bar and the sidebar via the
 * _KDE_NET_WM_BLUR_BEHIND_REGION hint. Unsupported compositors ignore it. */
static void mon_update_blur_region(App *app) {
#ifdef GDK_WINDOWING_X11
    if (!app || !app->window) return;
    GdkWindow *gw = gtk_widget_get_window(app->window);
    if (!gw || !GDK_IS_X11_WINDOW(gw)) return;
    Display *dpy = GDK_WINDOW_XDISPLAY(gw);
    Window xid = GDK_WINDOW_XID(gw);
    Atom atom = XInternAtom(dpy, "_KDE_NET_WM_BLUR_BEHIND_REGION", False);
    if (!atom) return;
    bool hdr = app->glass && app->prefs.header_blur &&
               app->prefs.header_transparency > 0;
    bool side = app->glass && app->prefs.sidebar_blur &&
                app->prefs.sidebar_transparency > 0;
    unsigned long rects[8];
    int n = 0;
    GtkWidget *areas[2] = {app->header, app->sidebar};
    bool wants[2] = {hdr, side};
    for (int i = 0; i < 2; i++) {
        GtkWidget *w = areas[i];
        if (!wants[i] || !w || !gtk_widget_get_visible(w)) continue;
        int width = gtk_widget_get_allocated_width(w);
        int height = gtk_widget_get_allocated_height(w);
        if (width <= 0 || height <= 0) continue;
        int x = 0, y = 0;
        if (!gtk_widget_translate_coordinates(w, app->window, 0, 0, &x, &y))
            continue;
        if (x < 0) {
            width += x;
            x = 0;
        }
        if (y < 0) {
            height += y;
            y = 0;
        }
        if (width <= 0 || height <= 0) continue;
        rects[n * 4 + 0] = (unsigned long)x;
        rects[n * 4 + 1] = (unsigned long)y;
        rects[n * 4 + 2] = (unsigned long)width;
        rects[n * 4 + 3] = (unsigned long)height;
        n++;
    }
    if (n > 0) {
        XChangeProperty(dpy, xid, atom, XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char *)rects, n * 4);
        XFlush(dpy);
        app->blur_region_set = true;
    } else if (app->blur_region_set) {
        XDeleteProperty(dpy, xid, atom);
        XFlush(dpy);
        app->blur_region_set = false;
    }
#else
    (void)app;
#endif
}

static void window_size_allocate_cb(GtkWidget *w, GdkRectangle *alloc,
                                    gpointer data) {
    (void)w;
    (void)alloc;
    mon_update_blur_region((App *)data);
}

/* ---------- process table model ---------- */

static const char *state_word(char st) {
    switch (st) {
    case 'R': return "Running";
    case 'S': return "Sleeping";
    case 'D': return "Disk sleep";
    case 'T': return "Stopped";
    case 't': return "Tracing";
    case 'Z': return "Zombie";
    case 'I': return "Idle";
    case 'X': return "Dead";
    default: return "Unknown";
    }
}

static const char *state_color(const UiTheme *t, char st) {
    switch (st) {
    case 'R': return t->good;
    case 'D': return t->accent2;
    case 'T': case 't': case 'Z': return t->warn;
    default: return t->dim;
    }
}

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
    case SORT_STATUS: {
        int c = strcmp(state_word(a->state), state_word(b->state));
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

static double row_height(int kind) {
    return kind == ROW_PROC ? PROC_ROW_H : GROUP_ROW_H;
}

static double total_rows_height(const App *app) {
    double h = PROC_PAD_TOP + PROC_PAD_BOTTOM;
    for (int i = 0; i < app->nrows; i++) h += row_height(app->rows[i].kind);
    return h;
}

static double proc_visible_height(const App *app) {
    int h = gtk_widget_get_allocated_height(app->proc_area);
    double clip = (double)h - PROC_HEADER_H - 2.0;
    return clip < 10.0 ? 10.0 : clip;
}

static double max_scroll_px(const App *app) {
    double m = total_rows_height(app) - proc_visible_height(app);
    return m > 0.0 ? m : 0.0;
}

static void clamp_scroll(App *app) {
    double m = max_scroll_px(app);
    if (app->scroll_px > m) app->scroll_px = m;
    if (app->scroll_px < 0.0) app->scroll_px = 0.0;
}

static void sort_top_indices(const App *app, int *idx, int n) {
    const MonSample *s = &app->sample;
    for (int i = 1; i < n; i++) {
        int key = idx[i];
        const MonProc *kp = &s->top[key];
        int j = i - 1;
        while (j >= 0 && proc_compare(app, kp, &s->top[idx[j]]) < 0) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = key;
    }
}

static void update_detail(App *app) {
    if (!app->detail_label) return;
    if (!app->have_sample) {
        gtk_label_set_text(GTK_LABEL(app->detail_label),
                           "Waiting for the first /proc sample...");
        if (app->end_btn) gtk_widget_set_sensitive(app->end_btn, FALSE);
        return;
    }
    if (app->sel_row >= 0 && app->sel_row < app->nrows &&
        app->rows[app->sel_row].kind == ROW_PROC) {
        const MonProc *p =
            &app->sample.top[app->rows[app->sel_row].top_idx];
        char rss[32], buf[512];
        mon_format_bytes(p->rss_kb * 1024ULL, rss, sizeof rss);
        snprintf(buf, sizeof buf,
                 "PID %ld  ·  %c %s  ·  %.1f%% CPU  ·  %s RAM  ·  %s",
                 p->pid, p->state ? p->state : '?',
                 state_word(p->state ? p->state : '?'), p->cpu_pct, rss,
                 p->cmd[0] ? p->cmd : p->name);
        gtk_label_set_text(GTK_LABEL(app->detail_label), buf);
        gtk_widget_set_tooltip_text(app->detail_label, buf);
        bool can_end = p->pid > 1 && p->pid != (long)getpid();
        if (app->end_btn) gtk_widget_set_sensitive(app->end_btn, can_end);
    } else if (app->nmatches > 0) {
        gtk_label_set_text(GTK_LABEL(app->detail_label),
                           "Expand a group or select a process to inspect it.");
        if (app->end_btn) gtk_widget_set_sensitive(app->end_btn, FALSE);
    } else {
        gtk_label_set_text(GTK_LABEL(app->detail_label),
                           app->filter[0]
                               ? "Press Esc to clear the filter."
                               : "No processes tracked.");
        if (app->end_btn) gtk_widget_set_sensitive(app->end_btn, FALSE);
    }
}

static void ensure_selected_visible(App *app) {
    if (app->sel_row < 0) return;
    int h = gtk_widget_get_allocated_height(app->proc_area);
    if (h <= 60) return;
    double clip = proc_visible_height(app);
    double local = PROC_PAD_TOP;
    for (int r = 0; r < app->sel_row && r < app->nrows; r++)
        local += row_height(app->rows[r].kind);
    double rh = row_height(app->rows[app->sel_row].kind);
    if (local < app->scroll_px) app->scroll_px = local;
    else if (local + rh > app->scroll_px + clip)
        app->scroll_px = local + rh - clip;
    clamp_scroll(app);
}

static void rebuild_matches(App *app) {
    const MonSample *s = &app->sample;
    char *needle = app->filter[0] ? g_utf8_casefold(app->filter, -1) : NULL;
    if (needle && !needle[0]) {
        g_free(needle);
        needle = NULL;
    }
    int apps[MON_MAX_PROCS], bgs[MON_MAX_PROCS];
    int na = 0, nb = 0;
    if (app->have_sample) {
        int n = s->ntop < MON_MAX_PROCS ? s->ntop : MON_MAX_PROCS;
        for (int i = 0; i < n; i++) {
            if (!proc_matches(&s->top[i], needle)) continue;
            if (s->top[i].is_app)
                apps[na++] = i;
            else
                bgs[nb++] = i;
        }
    }
    g_free(needle);
    sort_top_indices(app, apps, na);
    sort_top_indices(app, bgs, nb);

    app->max_cpu = 1.0;
    app->max_rss = 1.0;
    for (int i = 0; i < na; i++) {
        const MonProc *p = &s->top[apps[i]];
        if (p->cpu_pct > app->max_cpu) app->max_cpu = p->cpu_pct;
        if (p->rss_kb > app->max_rss) app->max_rss = (double)p->rss_kb;
    }
    for (int i = 0; i < nb; i++) {
        const MonProc *p = &s->top[bgs[i]];
        if (p->cpu_pct > app->max_cpu) app->max_cpu = p->cpu_pct;
        if (p->rss_kb > app->max_rss) app->max_rss = (double)p->rss_kb;
    }

    app->nrows = 0;
    app->shown_apps = na;
    app->shown_bg = nb;
    app->nmatches = na + nb;
    if (na > 0) {
        ProcRow *g = &app->rows[app->nrows++];
        g->kind = ROW_GROUP_APPS;
        g->top_idx = -1;
        g->count = na;
        if (!app->collapse_apps)
            for (int i = 0; i < na; i++) {
                ProcRow *r = &app->rows[app->nrows++];
                r->kind = ROW_PROC;
                r->top_idx = apps[i];
                r->count = 0;
            }
    }
    if (nb > 0) {
        ProcRow *g = &app->rows[app->nrows++];
        g->kind = ROW_GROUP_BG;
        g->top_idx = -1;
        g->count = nb;
        if (!app->collapse_bg)
            for (int i = 0; i < nb; i++) {
                ProcRow *r = &app->rows[app->nrows++];
                r->kind = ROW_PROC;
                r->top_idx = bgs[i];
                r->count = 0;
            }
    }

    int found = -1;
    if (app->selected_pid > 0) {
        for (int r = 0; r < app->nrows; r++) {
            if (app->rows[r].kind != ROW_PROC) continue;
            if (s->top[app->rows[r].top_idx].pid == app->selected_pid) {
                found = r;
                break;
            }
        }
    }
    if (found < 0 && app->nmatches > 0) {
        for (int r = 0; r < app->nrows; r++) {
            if (app->rows[r].kind == ROW_PROC) {
                found = r;
                break;
            }
        }
        if (found < 0) app->selected_pid = 0;
    }
    if (app->nmatches == 0) app->selected_pid = 0;
    app->sel_row = found;
    if (found >= 0)
        app->selected_pid = s->top[app->rows[found].top_idx].pid;
    /* Keep the user's scroll position across refreshes; sorting changes rows,
     * so forcing the selected row into view here would snap back to the top
     * on every tick. Selection-driven scrolling happens in select_row_at(). */
    clamp_scroll(app);
    update_detail(app);
}

static void select_row_at(App *app, int row) {
    if (row < 0 || row >= app->nrows) return;
    if (app->rows[row].kind != ROW_PROC) return;
    app->sel_row = row;
    app->selected_pid = app->sample.top[app->rows[row].top_idx].pid;
    ensure_selected_visible(app);
    update_detail(app);
    gtk_widget_queue_draw(app->proc_area);
}

static void move_selection(App *app, int dir, bool page) {
    if (app->nrows <= 0) return;
    int rows_per_page = (int)(proc_visible_height(app) / PROC_ROW_H);
    if (rows_per_page < 1) rows_per_page = 1;
    int steps = page ? rows_per_page : 1;
    int r = app->sel_row;
    if (r < 0) r = dir > 0 ? -1 : app->nrows;
    for (int k = 0; k < steps; k++) {
        int next = r;
        for (;;) {
            next += dir;
            if (next < 0 || next >= app->nrows) return;
            if (app->rows[next].kind == ROW_PROC) break;
        }
        r = next;
    }
    select_row_at(app, r);
}

static void jump_selection(App *app, bool to_end) {
    if (app->nrows <= 0) return;
    if (to_end) {
        for (int r = app->nrows - 1; r >= 0; r--)
            if (app->rows[r].kind == ROW_PROC) {
                select_row_at(app, r);
                return;
            }
    } else {
        for (int r = 0; r < app->nrows; r++)
            if (app->rows[r].kind == ROW_PROC) {
                select_row_at(app, r);
                return;
            }
    }
}

static void toggle_group(App *app, int kind) {
    if (kind == ROW_GROUP_APPS)
        app->collapse_apps = !app->collapse_apps;
    else
        app->collapse_bg = !app->collapse_bg;
    rebuild_matches(app);
    gtk_widget_queue_draw(app->proc_area);
}

static void do_sample(App *app);

static gboolean resample_cb(gpointer data) {
    App *app = data;
    app->resample_id = 0;
    if (app->destroyed) return G_SOURCE_REMOVE;
    if (!app->paused) do_sample(app);
    return G_SOURCE_REMOVE;
}

static void set_detail_message(App *app, const char *msg) {
    if (!app->detail_label) return;
    gtk_label_set_text(GTK_LABEL(app->detail_label), msg);
    gtk_widget_set_tooltip_text(app->detail_label, msg);
}

static void perform_end_task(App *app, long pid, const char *name) {
    if (pid <= 1 || pid == (long)getpid()) {
        set_detail_message(app, "Refusing to end this process.");
        return;
    }
    char procpath[64];
    snprintf(procpath, sizeof procpath, "/proc/%ld", pid);
    struct stat stb;
    if (stat(procpath, &stb) != 0) {
        set_detail_message(app, "Process has already exited.");
        return;
    }
    if (stb.st_uid != getuid() && getuid() != 0) {
        char msg[200];
        snprintf(msg, sizeof msg,
                 "Permission denied: PID %ld is owned by another user.", pid);
        set_detail_message(app, msg);
        return;
    }
    if (kill((pid_t)pid, SIGTERM) == 0) {
        char msg[220];
        snprintf(msg, sizeof msg, "Sent SIGTERM to %s (PID %ld).", name, pid);
        set_detail_message(app, msg);
        if (app->resample_id) g_source_remove(app->resample_id);
        app->resample_id = g_timeout_add(350, resample_cb, app);
    } else {
        char msg[220];
        snprintf(msg, sizeof msg, "Could not end %s (PID %ld): %s", name, pid,
                 g_strerror(errno));
        set_detail_message(app, msg);
    }
}

static void end_task_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    App *app = data;
    if (app->sel_row < 0 || app->sel_row >= app->nrows) return;
    if (app->rows[app->sel_row].kind != ROW_PROC) return;
    const MonProc *p = &app->sample.top[app->rows[app->sel_row].top_idx];
    if (p->pid <= 1 || p->pid == (long)getpid()) return;
    long pid = p->pid;
    char name[40];
    g_strlcpy(name, p->name, sizeof name);

    GtkWidget *dlg = gtk_message_dialog_new(
        GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "End %s?", name);
    add_class(dlg, "mon-dialog");
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dlg),
        "Send SIGTERM to PID %ld? Unsaved work in that process may be lost.",
        pid);
    gtk_dialog_add_button(GTK_DIALOG(dlg), "Cancel", GTK_RESPONSE_CANCEL);
    GtkWidget *ok =
        gtk_dialog_add_button(GTK_DIALOG(dlg), "End task", GTK_RESPONSE_ACCEPT);
    add_class(ok, "mon-danger");
    gtk_widget_show_all(dlg);
    gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (app->destroyed) return;
    if (app->proc_area) gtk_widget_grab_focus(app->proc_area);
    if (resp == GTK_RESPONSE_ACCEPT) perform_end_task(app, pid, name);
}

/* ---------- drawing: logo + Processes page ---------- */

static gboolean draw_logo_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    const UiTheme *t = app->theme;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    double s = width < height ? width : height;
    double x = (width - s) / 2.0, y = (height - s) / 2.0;
    rounded_rect(cr, x, y, s, s, s * 0.30);
    set_color(cr, t->accent, 1.0);
    cairo_fill(cr);
    cairo_save(cr);
    rounded_rect(cr, x, y, s, s, s * 0.30);
    cairo_clip(cr);
    const double px[5] = {0.16, 0.34, 0.50, 0.66, 0.84};
    const double py[5] = {0.42, 0.58, 0.30, 0.54, 0.40};
    cairo_move_to(cr, x + s * px[0], y + s * py[0]);
    for (int i = 1; i < 5; i++) cairo_line_to(cr, x + s * px[i], y + s * py[i]);
    set_color(cr, t->bg, 1.0);
    cairo_set_line_width(cr, s * 0.10);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke(cr);
    cairo_restore(cr);
    return FALSE;
}

static void proc_columns(int width, double *mem_x, double *cpu_x,
                         double *status_x, double *pid_x) {
    *mem_x = (double)width - 16.0 - 118.0;
    *cpu_x = *mem_x - 106.0;
    *status_x = *cpu_x - 104.0;
    *pid_x = *status_x - 78.0;
}

static bool sort_default_desc(int key) {
    return key == SORT_CPU || key == SORT_MEM;
}

static void sort_label(char *out, size_t outsz, const char *label,
                       const App *app, int key) {
    if (app->prefs.sort_key == key)
        snprintf(out, outsz, "%s %s", label, app->prefs.sort_desc ? "▼" : "▲");
    else
        snprintf(out, outsz, "%s", label);
}

static void draw_scrollbar(App *app, cairo_t *cr, int W) {
    double maxs = max_scroll_px(app);
    if (maxs <= 0.0) return;
    double track_y = PROC_HEADER_H + 8.0;
    double track_h = (double)gtk_widget_get_allocated_height(app->proc_area) -
                     PROC_HEADER_H - 16.0;
    if (track_h < 20.0) return;
    double x = (double)W - 10.0, w = 4.0;
    const UiTheme *t = app->theme;
    rounded_rect(cr, x, track_y, w, track_h, 2.0);
    set_color(cr, t->border, 0.55);
    cairo_fill(cr);
    double total = total_rows_height(app);
    double clip = proc_visible_height(app);
    double frac = total > 0 ? clip / total : 1.0;
    if (frac > 1.0) frac = 1.0;
    double thumb_h = track_h * frac;
    if (thumb_h < 22.0) thumb_h = 22.0;
    if (thumb_h > track_h) thumb_h = track_h;
    double range = track_h - thumb_h;
    double pos = maxs > 0 ? range * app->scroll_px / maxs : 0.0;
    rounded_rect(cr, x, track_y + pos, w, thumb_h, 2.0);
    set_color(cr, t->accent, 0.9);
    cairo_fill(cr);
}

static gboolean draw_proc_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    text_render_begin(cr);
    const UiTheme *t = app->theme;
    int W = gtk_widget_get_allocated_width(w);
    int H = gtk_widget_get_allocated_height(w);
    if (W < 200 || H < 120) return FALSE;

    /* Panel shell. */
    rounded_rect(cr, 0.5, 0.5, W - 1.0, H - 1.0, 12.0);
    set_color(cr, t->card, 0.97);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_save(cr);
    rounded_rect(cr, 0.5, 0.5, W - 1.0, H - 1.0, 12.0);
    cairo_clip(cr);
    cairo_rectangle(cr, 1.0, 1.0, W - 2.0, PROC_HEADER_H);
    set_color(cr, t->panel, 1.0);
    cairo_fill(cr);
    cairo_restore(cr);

    double mem_x, cpu_x, status_x, pid_x;
    proc_columns(W, &mem_x, &cpu_x, &status_x, &pid_x);
    double right_edge = (double)W - 16.0;

    /* Header labels and aggregates. */
    char head[64];
    sort_label(head, sizeof head, "Name", app, SORT_NAME);
    draw_text(cr, 14.0, 12.0, "Sans Bold 8.5", app->prefs.sort_key == SORT_NAME
                                                    ? t->text : t->dim,
              1.0, head, false);
    sort_label(head, sizeof head, "PID", app, SORT_PID);
    draw_text(cr, status_x - 12.0, 12.0, "Sans Bold 8.5",
              app->prefs.sort_key == SORT_PID ? t->text : t->dim, 1.0, head,
              true);
    sort_label(head, sizeof head, "Status", app, SORT_STATUS);
    draw_text(cr, status_x + 10.0, 12.0, "Sans Bold 8.5",
              app->prefs.sort_key == SORT_STATUS ? t->text : t->dim, 1.0, head,
              false);

    double total_cpu = app->have_sample ? app->sample.cpu_pct : 0.0;
    double total_mem = app->have_sample ? app->sample.mem_pct : 0.0;
    char big[32];
    snprintf(big, sizeof big, "%.0f%%", total_cpu);
    draw_text(cr, mem_x - 11.0, 3.0, "Sans Bold 12", t->accent, 1.0, big, true);
    sort_label(head, sizeof head, "CPU", app, SORT_CPU);
    draw_text(cr, cpu_x + 10.0, 23.0, "Sans Bold 7.5",
              app->prefs.sort_key == SORT_CPU ? t->accent : t->dim, 1.0, head,
              false);
    snprintf(big, sizeof big, "%.0f%%", total_mem);
    draw_text(cr, right_edge - 11.0, 3.0, "Sans Bold 12", t->accent2, 1.0, big,
              true);
    sort_label(head, sizeof head, "MEMORY", app, SORT_MEM);
    draw_text(cr, mem_x + 10.0, 23.0, "Sans Bold 7.5",
              app->prefs.sort_key == SORT_MEM ? t->accent2 : t->dim, 1.0, head,
              false);

    set_color(cr, t->border, 0.85);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, 1.0, PROC_HEADER_H - 0.5);
    cairo_line_to(cr, W - 1.0, PROC_HEADER_H - 0.5);
    cairo_stroke(cr);

    /* Rows clipped below the header. */
    cairo_save(cr);
    cairo_rectangle(cr, 1.5, PROC_HEADER_H + 0.5, W - 3.0, H - PROC_HEADER_H - 2.0);
    cairo_clip(cr);

    if (!app->have_sample || app->nmatches == 0 || app->nrows == 0) {
        const char *msg;
        if (!app->have_sample)
            msg = "Sampling /proc…";
        else if (app->filter[0] && app->nmatches == 0)
            msg = "No tracked processes match this filter.";
        else if (app->nmatches == 0)
            msg = "No processes tracked.";
        else
            msg = "All groups are collapsed — click a group to expand it.";
        draw_text_centered(cr, 0.0, PROC_HEADER_H, (double)W,
                            (double)H - PROC_HEADER_H, "Sans 9.5", t->dim, 0.85,
                            msg);
        cairo_restore(cr);
        return FALSE;
    }

    clamp_scroll(app);
    double content_top = PROC_HEADER_H + 1.0;
    double local_y = PROC_PAD_TOP;
    double max_cpu = app->max_cpu > 4.0 ? app->max_cpu : 4.0;
    double max_rss = app->max_rss > 1.0 ? app->max_rss : 1.0;
    double mem_w = (double)W - 19.0 - (mem_x + 3.0);
    double cpu_w = mem_x - cpu_x - 6.0;
    if (mem_w < 20.0) mem_w = 20.0;
    if (cpu_w < 20.0) cpu_w = 20.0;

    double clip_x1, clip_y1, clip_x2, clip_y2;
    cairo_clip_extents(cr, &clip_x1, &clip_y1, &clip_x2, &clip_y2);
    (void)clip_x1;
    (void)clip_x2;
    for (int r = 0; r < app->nrows; r++) {
        const ProcRow *row = &app->rows[r];
        double rh = row_height(row->kind);
        double sy = content_top + local_y - app->scroll_px;
        local_y += rh;
        if (sy + rh < content_top || sy > (double)H) continue;
        if (sy + rh < clip_y1 - 2.0 || sy > clip_y2 + 2.0) continue;

        if (row->kind == ROW_GROUP_APPS || row->kind == ROW_GROUP_BG) {
            bool apps = row->kind == ROW_GROUP_APPS;
            bool collapsed = apps ? app->collapse_apps : app->collapse_bg;
            if (r == app->hover_row) {
                rounded_rect(cr, 6.0, sy + 1.0, W - 12.0, rh - 2.0, 6.0);
                set_color(cr, t->text, 0.05);
                cairo_fill(cr);
            }
            double cy = sy + rh / 2.0;
            cairo_new_path(cr);
            if (collapsed) {
                cairo_move_to(cr, 13.0, cy - 4.0);
                cairo_line_to(cr, 13.0, cy + 4.0);
                cairo_line_to(cr, 18.0, cy);
            } else {
                cairo_move_to(cr, 12.0, cy - 3.0);
                cairo_line_to(cr, 20.0, cy - 3.0);
                cairo_line_to(cr, 16.0, cy + 2.0);
            }
            cairo_close_path(cr);
            set_color(cr, t->accent, 0.95);
            cairo_fill(cr);
            const char *title = apps ? "Apps" : "Background & system";
            draw_text(cr, 30.0, sy + 6.0, "Sans Bold 9", apps ? t->accent
                                                              : t->accent2,
                      1.0, title, false);
            char cnt[32];
            snprintf(cnt, sizeof cnt, "(%d)", row->count);
            double tw = text_width(cr, "Sans Bold 9", title);
            draw_text(cr, 30.0 + tw + 7.0, sy + 6.0, "Sans 8.5", t->dim, 0.9,
                      cnt, false);
            set_color(cr, t->border, 0.35);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, 14.0, sy + rh - 0.5);
            cairo_line_to(cr, W - 20.0, sy + rh - 0.5);
            cairo_stroke(cr);
            continue;
        }

        const MonProc *p = &app->sample.top[row->top_idx];
        bool sel = r == app->sel_row;
        if (sel || r == app->hover_row) {
            rounded_rect(cr, 6.0, sy + 2.0, W - 12.0, rh - 4.0, 7.0);
            set_color(cr, sel ? t->accent : t->text, sel ? 0.14 : 0.055);
            cairo_fill(cr);
        }
        if (sel) {
            rounded_rect(cr, 6.0, sy + 5.0, 3.0, rh - 10.0, 1.5);
            set_color(cr, t->accent, 0.95);
            cairo_fill(cr);
        }

        /* Real icon from the icon theme if one exists, else a quiet
         * monochrome initial tile. */
        GdkPixbuf *pb = get_proc_icon(app, p->name);
        if (pb) {
            draw_pixbuf_centered(cr, pb, 13.0, sy + 4.0, 24.0, 24.0);
        } else {
            rounded_rect(cr, 14.0, sy + 4.0, 22.0, 22.0, 6.0);
            set_color(cr, t->text, p->is_app ? 0.12 : 0.07);
            cairo_fill_preserve(cr);
            set_color(cr, t->border, 0.8);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);
            char letter[2] = {'?', '\0'};
            if (p->name[0] && g_ascii_isalpha(p->name[0]))
                letter[0] = (char)g_ascii_toupper(p->name[0]);
            draw_text_centered(cr, 14.0, sy + 4.0, 22.0, 22.0, "Sans Bold 8.5",
                               t->dim, 0.95, letter);
        }

        /* Name. */
        double name_x = 44.0;
        double name_w = pid_x - name_x - 8.0;
        draw_text_ellipsized(cr, name_x, sy + 6.0, name_w,
                             sel ? "Sans Bold 9" : "Sans 9", t->text, 0.96,
                             p->name);
        /* PID. */
        char num[64];
        snprintf(num, sizeof num, "%ld", p->pid);
        draw_text(cr, status_x - 12.0, sy + 7.0, "Monospace 8.5", t->dim, 0.95,
                  num, true);
        /* Status dot + word. */
        const char *st_col = state_color(t, p->state ? p->state : '?');
        cairo_arc(cr, status_x + 14.0, sy + rh / 2.0, 3.0, 0, 2.0 * MON_PI);
        set_color(cr, st_col, 0.95);
        cairo_fill(cr);
        draw_text_ellipsized(cr, status_x + 22.0, sy + 7.0,
                             cpu_x - status_x - 30.0, "Sans 8.5", st_col, 0.95,
                             state_word(p->state ? p->state : '?'));
        /* CPU heat cell. */
        double cfrac = p->cpu_pct / max_cpu;
        if (cfrac > 1.0) cfrac = 1.0;
        if (cfrac < 0.0) cfrac = 0.0;
        double calpha = 0.04 + 0.52 * sqrt(cfrac) + (sel ? 0.10 : 0.0);
        rounded_rect(cr, cpu_x + 3.0, sy + 3.0, cpu_w, rh - 6.0, 6.0);
        set_color(cr, t->accent, calpha);
        cairo_fill(cr);
        snprintf(num, sizeof num, "%.1f%%", p->cpu_pct);
        draw_text(cr, mem_x - 11.0, sy + 8.0, "Monospace 8.5", t->text, 0.96,
                  num, true);
        /* Memory heat cell. */
        double mfrac = (double)p->rss_kb / max_rss;
        if (mfrac > 1.0) mfrac = 1.0;
        if (mfrac < 0.0) mfrac = 0.0;
        double malpha = 0.04 + 0.52 * sqrt(mfrac) + (sel ? 0.10 : 0.0);
        rounded_rect(cr, mem_x + 3.0, sy + 3.0, mem_w, rh - 6.0, 6.0);
        set_color(cr, t->accent2, malpha);
        cairo_fill(cr);
        mon_format_bytes(p->rss_kb * 1024ULL, num, sizeof num);
        draw_text(cr, right_edge - 11.0, sy + 8.0, "Monospace 8.5", t->text, 0.92,
                  num, true);
    }
    cairo_restore(cr);
    draw_scrollbar(app, cr, W);
    return FALSE;
}

/* Queue a redraw for just one table row (or the header strip) so hover
 * tracking never repaints the whole process list. */
static void invalidate_proc_row(App *app, int row) {
    if (!app->proc_area) return;
    int W = gtk_widget_get_allocated_width(app->proc_area);
    if (row < 0 || row >= app->nrows) {
        gtk_widget_queue_draw_area(app->proc_area, 0, 0, W, (int)PROC_HEADER_H);
        return;
    }
    double content_top = PROC_HEADER_H + 1.0;
    double y = PROC_PAD_TOP;
    for (int r = 0; r < row; r++) y += row_height(app->rows[r].kind);
    double sy = content_top + y - app->scroll_px;
    int top = (int)floor(sy) - 2;
    int bottom = (int)ceil(sy + row_height(app->rows[row].kind)) + 2;
    if (bottom < (int)PROC_HEADER_H) return;
    if (top < (int)PROC_HEADER_H) top = (int)PROC_HEADER_H;
    gtk_widget_queue_draw_area(app->proc_area, 0, top, W, bottom - top);
}

static bool row_at_y(App *app, double py, int *row_out) {
    double content_top = PROC_HEADER_H + 1.0;
    double target = py - content_top + app->scroll_px;
    double y = PROC_PAD_TOP;
    for (int r = 0; r < app->nrows; r++) {
        double rh = row_height(app->rows[r].kind);
        if (target >= y && target < y + rh) {
            *row_out = r;
            return true;
        }
        y += rh;
    }
    return false;
}

static gboolean proc_press_cb(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    App *app = data;
    if (ev->type != GDK_BUTTON_PRESS) return FALSE;
    gtk_widget_grab_focus(w);
    if (ev->button != 1) return TRUE;
    int W = gtk_widget_get_allocated_width(w);
    if (ev->y < PROC_HEADER_H) {
        double mem_x, cpu_x, status_x, pid_x;
        proc_columns(W, &mem_x, &cpu_x, &status_x, &pid_x);
        int key;
        if (ev->x < pid_x) key = SORT_NAME;
        else if (ev->x < status_x) key = SORT_PID;
        else if (ev->x < cpu_x) key = SORT_STATUS;
        else if (ev->x < mem_x) key = SORT_CPU;
        else key = SORT_MEM;
        if (key == app->prefs.sort_key) {
            app->prefs.sort_desc = !app->prefs.sort_desc;
        } else {
            app->prefs.sort_key = key;
            app->prefs.sort_desc = sort_default_desc(key);
        }
        prefs_save(&app->prefs);
        if (app->have_sample) rebuild_matches(app);
        gtk_widget_queue_draw(w);
        return TRUE;
    }
    int row = -1;
    if (row_at_y(app, ev->y, &row)) {
        if (app->rows[row].kind == ROW_PROC)
            select_row_at(app, row);
        else
            toggle_group(app, app->rows[row].kind);
    }
    return TRUE;
}

static gboolean proc_scroll_cb(GtkWidget *w, GdkEventScroll *ev, gpointer data) {
    (void)w;
    App *app = data;
    double delta = 0.0;
    if (ev->direction == GDK_SCROLL_UP) delta = -3.0 * PROC_ROW_H;
    else if (ev->direction == GDK_SCROLL_DOWN) delta = 3.0 * PROC_ROW_H;
    else if (ev->direction == GDK_SCROLL_SMOOTH) {
        if (ev->delta_y < 0) delta = ev->delta_y * 3.0 * PROC_ROW_H;
        else if (ev->delta_y > 0) delta = ev->delta_y * 3.0 * PROC_ROW_H;
    }
    if (delta == 0.0) return FALSE;
    app->scroll_px += delta;
    clamp_scroll(app);
    gtk_widget_queue_draw(app->proc_area);
    return TRUE;
}

static void set_widget_cursor(GtkWidget *w, bool pointer) {
    static GdkCursor *hand = NULL, *arrow = NULL;
    GdkDisplay *d = gtk_widget_get_display(w);
    if (!hand) hand = gdk_cursor_new_from_name(d, "pointer");
    if (!arrow) arrow = gdk_cursor_new_from_name(d, "default");
    GdkWindow *win = gtk_widget_get_window(w);
    if (win) gdk_window_set_cursor(win, pointer ? hand : arrow);
}

static int header_col_at(int W, double x) {
    double mem_x, cpu_x, status_x, pid_x;
    proc_columns(W, &mem_x, &cpu_x, &status_x, &pid_x);
    if (x < pid_x) return 0;
    if (x < status_x) return 1;
    if (x < cpu_x) return 2;
    if (x < mem_x) return 3;
    return 4;
}

static gboolean proc_motion_cb(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    App *app = data;
    int W = gtk_widget_get_allocated_width(w);
    int hrow = -1, hcol = -1;
    if (ev->y < PROC_HEADER_H) {
        hcol = header_col_at(W, ev->x);
    } else {
        int row = -1;
        if (row_at_y(app, ev->y, &row)) hrow = row;
    }
    bool hand = hcol >= 0 ||
                (hrow >= 0 && app->rows[hrow].kind != ROW_PROC);
    if (hrow != app->hover_row) {
        int old_row = app->hover_row;
        app->hover_row = hrow;
        if (old_row >= 0) invalidate_proc_row(app, old_row);
        if (hrow >= 0) invalidate_proc_row(app, hrow);
    }
    app->hover_col = hcol;
    set_widget_cursor(w, hand);
    return FALSE;
}

static gboolean proc_leave_cb(GtkWidget *w, GdkEventCrossing *ev,
                              gpointer data) {
    (void)ev;
    App *app = data;
    if (app->hover_row != -1) {
        invalidate_proc_row(app, app->hover_row);
        app->hover_row = -1;
    }
    app->hover_col = -1;
    set_widget_cursor(w, false);
    return FALSE;
}

/* ---------- drawing: Performance page ---------- */

static const char *resource_color(const UiTheme *t, int res) {
    switch (res) {
    case RES_CPU: return t->accent;
    case RES_MEM: return t->accent2;
    case RES_SWAP: return t->warn;
    case RES_NET:
    default: return t->good;
    }
}

static const double *resource_history(const App *app, int res) {
    switch (res) {
    case RES_CPU: return app->cpu_hist;
    case RES_MEM: return app->mem_hist;
    case RES_SWAP: return app->swap_hist;
    case RES_NET:
    default: return app->net_rx_hist;
    }
}

static double history_peak(const double *hist, int count) {
    double m = 0.0;
    for (int i = 0; i < count; i++)
        if (hist[i] > m) m = hist[i];
    return m;
}

static double net_peak(const App *app) {
    double m = history_peak(app->net_rx_hist, app->hist_count);
    double tpeak = history_peak(app->net_tx_hist, app->hist_count);
    if (tpeak > m) m = tpeak;
    if (m < 1024.0) m = 1024.0;
    return m;
}

static void draw_grid(cairo_t *cr, const UiTheme *t, double x, double y,
                      double w, double h) {
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_set_line_width(cr, 1.0);
    for (int i = 0; i <= 3; i++) {
        double gy = y + h * i / 3.0 + 0.5;
        set_color(cr, t->border, 0.40);
        cairo_move_to(cr, x, gy);
        cairo_line_to(cr, x + w, gy);
        cairo_stroke(cr);
    }
    for (int i = 1; i < 6; i++) {
        double gx = x + w * i / 6.0 + 0.5;
        set_color(cr, t->border, 0.18);
        cairo_move_to(cr, gx, y);
        cairo_line_to(cr, gx, y + h);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

/* Smoothed line with gradient fill for values scaled to [0,maxv]. */
static void draw_curve(cairo_t *cr, const double *hist, int count, double x,
                       double y, double w, double h, double maxv,
                       const char *color, double line_w, double fill_alpha) {
    if (count <= 0 || maxv <= 0.0 || w <= 1.0 || h <= 1.0) return;
    if (count > HIST_LEN) count = HIST_LEN;
    /* Fill the available width whether we have 2 samples or the full 120. */
    double step = count > 1 ? w / (double)(count - 1)
                            : w / (double)(HIST_LEN - 1);
    double start_x = x;
    double px[HIST_LEN], py[HIST_LEN];
    for (int i = 0; i < count; i++) {
        double v = hist[i];
        if (v < 0) v = 0;
        if (v > maxv) v = maxv;
        px[i] = count == 1 ? x + w : start_x + i * step;
        py[i] = y + h * (1.0 - v / maxv);
    }
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    if (count > 1) {
        cairo_new_path(cr);
        cairo_move_to(cr, px[0], y + h);
        cairo_line_to(cr, px[0], py[0]);
        for (int i = 0; i < count - 1; i++) {
            double xm = (px[i] + px[i + 1]) / 2.0;
            cairo_curve_to(cr, xm, py[i], xm, py[i + 1], px[i + 1], py[i + 1]);
        }
        cairo_line_to(cr, px[count - 1], y + h);
        cairo_close_path(cr);
        double r = 0.8, g = 0.8, b = 0.8;
        parse_hex(color, &r, &g, &b);
        cairo_pattern_t *pat = cairo_pattern_create_linear(0, y, 0, y + h);
        cairo_pattern_add_color_stop_rgba(pat, 0.0, r, g, b, fill_alpha);
        cairo_pattern_add_color_stop_rgba(pat, 1.0, r, g, b, 0.01);
        cairo_set_source(cr, pat);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);

        cairo_new_path(cr);
        cairo_move_to(cr, px[0], py[0]);
        for (int i = 0; i < count - 1; i++) {
            double xm = (px[i] + px[i + 1]) / 2.0;
            cairo_curve_to(cr, xm, py[i], xm, py[i + 1], px[i + 1], py[i + 1]);
        }
        set_color(cr, color, 1.0);
        cairo_set_line_width(cr, line_w);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_stroke(cr);
    }
    double lx = px[count - 1], ly = py[count - 1];
    double dot_r = line_w + 1.0;
    set_color(cr, color, 0.22);
    cairo_arc(cr, lx, ly, dot_r + 3.0, 0, 2.0 * MON_PI);
    cairo_fill(cr);
    set_color(cr, color, 1.0);
    cairo_arc(cr, lx, ly, dot_r, 0, 2.0 * MON_PI);
    cairo_fill(cr);
    cairo_restore(cr);
}

static void draw_mini_graph(App *app, cairo_t *cr, int res, double x, double y,
                            double w, double h, const char *color) {
    const UiTheme *t = app->theme;
    if (w < 10 || h < 10) return;
    rounded_rect(cr, x, y, w, h, 7.0);
    set_color(cr, t->bg, 0.55);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.55);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    if (app->hist_count <= 0) return;
    double ix = x + 4.0, iy = y + 4.0, iw = w - 8.0, ih = h - 8.0;
    if (iw < 4 || ih < 4) return;
    if (res == RES_NET) {
        double peak = net_peak(app);
        draw_curve(cr, app->net_tx_hist, app->hist_count, ix, iy, iw, ih, peak,
                   t->accent2, 1.4, 0.10);
        draw_curve(cr, app->net_rx_hist, app->hist_count, ix, iy, iw, ih, peak,
                   t->good, 1.4, 0.12);
    } else {
        draw_curve(cr, resource_history(app, res), app->hist_count, ix, iy, iw,
                   ih, 100.0, color, 1.5, 0.22);
    }
}

static void draw_stat_tile(cairo_t *cr, const UiTheme *t, double x, double y,
                           double w, double h, const char *cap, const char *val,
                           const char *sub, const char *accent) {
    rounded_rect(cr, x, y, w, h, 9.0);
    set_color(cr, t->panel, 0.85);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.6);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_arc(cr, x + 13.0, y + 15.0, 2.5, 0, 2.0 * MON_PI);
    set_color(cr, accent, 0.95);
    cairo_fill(cr);
    draw_text_ellipsized(cr, x + 21.0, y + 8.0, w - 30.0, "Sans Bold 7.5",
                         t->dim, 1.0, cap);
    draw_text_ellipsized(cr, x + 11.0, y + 23.0, w - 22.0, "Sans Bold 10.5",
                         t->text, 0.96, val);
    if (h >= 58.0)
        draw_text_ellipsized(cr, x + 11.0, y + 42.0, w - 22.0, "Sans 7.5",
                             t->dim, 0.9, sub);
}

static void draw_perf_stats(App *app, cairo_t *cr, int res, double x, double y,
                            double w, double h) {
    const UiTheme *t = app->theme;
    const MonSample *s = &app->sample;
    char cap[4][28], val[4][80], sub[4][80];
    char used[32] = "", avail[32] = "", total[32] = "", sused[32] = "",
         sfree[32] = "", stotal[32] = "", up[24] = "";
    char rx[32] = "", tx[32] = "", rxr[32] = "", txr[32] = "", peakbuf[32] = "";
    switch (res) {
    case RES_CPU:
        snprintf(cap[0], sizeof cap[0], "UTILIZATION");
        snprintf(val[0], sizeof val[0], "%.1f%%", s->cpu_pct);
        snprintf(sub[0], sizeof sub[0], "system total");
        snprintf(cap[1], sizeof cap[1], "LOAD AVERAGE");
        snprintf(val[1], sizeof val[1], "%.2f %.2f %.2f", s->load[0],
                 s->load[1], s->load[2]);
        snprintf(sub[1], sizeof sub[1], "1 / 5 / 15 min");
        format_uptime(s->uptime, up, sizeof up);
        snprintf(cap[2], sizeof cap[2], "UPTIME");
        snprintf(val[2], sizeof val[2], "%s", up);
        snprintf(sub[2], sizeof sub[2], "since boot");
        snprintf(cap[3], sizeof cap[3], "PROCESSES");
        snprintf(val[3], sizeof val[3], "%llu", s->procs);
        snprintf(sub[3], sizeof sub[3], "%llu running", s->running);
        break;
    case RES_MEM:
        mon_format_bytes(s->mem_used_kb * 1024ULL, used, sizeof used);
        mon_format_bytes(s->mem_avail_kb * 1024ULL, avail, sizeof avail);
        mon_format_bytes(s->mem_total_kb * 1024ULL, total, sizeof total);
        mon_format_bytes(s->swap_used_kb * 1024ULL, sused, sizeof sused);
        snprintf(cap[0], sizeof cap[0], "IN USE");
        snprintf(val[0], sizeof val[0], "%s", used);
        snprintf(sub[0], sizeof sub[0], "%.1f%% of total", s->mem_pct);
        snprintf(cap[1], sizeof cap[1], "AVAILABLE");
        snprintf(val[1], sizeof val[1], "%s", avail);
        snprintf(sub[1], sizeof sub[1], "can be reclaimed");
        snprintf(cap[2], sizeof cap[2], "TOTAL");
        snprintf(val[2], sizeof val[2], "%s", total);
        snprintf(sub[2], sizeof sub[2], "physical memory");
        snprintf(cap[3], sizeof cap[3], "SWAP USED");
        snprintf(val[3], sizeof val[3], "%s", sused);
        snprintf(sub[3], sizeof sub[3], "%.1f%% of swap", s->swap_pct);
        break;
    case RES_SWAP:
        mon_format_bytes(s->swap_used_kb * 1024ULL, sused, sizeof sused);
        mon_format_bytes(s->swap_free_kb * 1024ULL, sfree, sizeof sfree);
        mon_format_bytes(s->swap_total_kb * 1024ULL, stotal, sizeof stotal);
        snprintf(cap[0], sizeof cap[0], "IN USE");
        snprintf(val[0], sizeof val[0], "%s", sused);
        snprintf(sub[0], sizeof sub[0], "%.1f%% of swap", s->swap_pct);
        snprintf(cap[1], sizeof cap[1], "FREE");
        snprintf(val[1], sizeof val[1], "%s", sfree);
        snprintf(sub[1], sizeof sub[1], "available");
        snprintf(cap[2], sizeof cap[2], "TOTAL");
        snprintf(val[2], sizeof val[2], "%s", stotal);
        snprintf(sub[2], sizeof sub[2], "configured");
        snprintf(cap[3], sizeof cap[3], "ACTIVITY");
        snprintf(val[3], sizeof val[3], "%.1f%%", s->swap_pct);
        snprintf(sub[3], sizeof sub[3], "currently used");
        break;
    case RES_NET:
    default:
        format_rate(s->net_rx_rate, rxr, sizeof rxr);
        format_rate(s->net_tx_rate, txr, sizeof txr);
        format_rate(net_peak(app), peakbuf, sizeof peakbuf);
        mon_format_bytes(s->net_rx_bytes, rx, sizeof rx);
        mon_format_bytes(s->net_tx_bytes, tx, sizeof tx);
        snprintf(cap[0], sizeof cap[0], "DOWNLOAD");
        snprintf(val[0], sizeof val[0], "%s", rxr);
        snprintf(sub[0], sizeof sub[0], "total %s", rx);
        snprintf(cap[1], sizeof cap[1], "UPLOAD");
        snprintf(val[1], sizeof val[1], "%s", txr);
        snprintf(sub[1], sizeof sub[1], "total %s", tx);
        snprintf(cap[2], sizeof cap[2], "PEAK");
        snprintf(val[2], sizeof val[2], "%s", peakbuf);
        snprintf(sub[2], sizeof sub[2], "recent peak");
        snprintf(cap[3], sizeof cap[3], "SAMPLES");
        snprintf(val[3], sizeof val[3], "%d", app->hist_count);
        snprintf(sub[3], sizeof sub[3], "of 120 buffered");
        break;
    }
    double gap = 10.0;
    double tw = (w - 3.0 * gap) / 4.0;
    if (tw < 30.0) return;
    const char *accent = resource_color(t, res);
    for (int i = 0; i < 4; i++)
        draw_stat_tile(cr, t, x + i * (tw + gap), y, tw, h, cap[i], val[i],
                       sub[i], accent);
}

static void draw_comp_bar(cairo_t *cr, const UiTheme *t, double x, double y,
                          double w, double h, double frac, const char *color) {
    if (w < 8 || h < 4) return;
    rounded_rect(cr, x, y, w, h, h / 2.0);
    set_color(cr, t->border, 0.65);
    cairo_fill(cr);
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    if (frac * w > 0.6) {
        cairo_save(cr);
        rounded_rect(cr, x, y, w, h, h / 2.0);
        cairo_clip(cr);
        cairo_rectangle(cr, x, y, w * frac, h);
        set_color(cr, color, 0.95);
        cairo_fill(cr);
        cairo_restore(cr);
    }
}

static void draw_split_bar(cairo_t *cr, const UiTheme *t, double x, double y,
                           double w, double h, double frac, const char *ca,
                           const char *cb) {
    if (w < 8 || h < 4) return;
    rounded_rect(cr, x, y, w, h, h / 2.0);
    set_color(cr, t->border, 0.65);
    cairo_fill(cr);
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    if (frac <= 0.0 || frac >= 1.0) return;
    cairo_save(cr);
    rounded_rect(cr, x, y, w, h, h / 2.0);
    cairo_clip(cr);
    cairo_rectangle(cr, x, y, w * frac, h);
    set_color(cr, ca, 0.95);
    cairo_fill(cr);
    cairo_rectangle(cr, x + w * frac, y, w * (1.0 - frac), h);
    set_color(cr, cb, 0.85);
    cairo_fill(cr);
    cairo_restore(cr);
}

static void draw_legend(cairo_t *cr, const UiTheme *t, double x, double y,
                        const char *color, const char *text) {
    cairo_arc(cr, x + 4.0, y + 7.0, 3.0, 0, 2.0 * MON_PI);
    set_color(cr, color, 0.95);
    cairo_fill(cr);
    draw_text(cr, x + 13.0, y, "Sans 8.5", t->text, 0.9, text, false);
}

static void draw_perf_details(App *app, cairo_t *cr, int res, double x,
                              double y, double w, double h) {
    const UiTheme *t = app->theme;
    const MonSample *s = &app->sample;
    if (h < 20.0) return;
    if (res == RES_CPU) {
        char cap[72];
        snprintf(cap, sizeof cap, "PER-CORE  ·  %d logical processors", s->ncpu);
        draw_text(cr, x, y, "Sans Bold 7.5", t->dim, 1.0, cap, false);
        if (!app->prefs.show_cores) {
            draw_text(cr, x, y + 24.0, "Sans 9", t->dim, 0.85,
                      "Per-core panel is hidden in Preferences.", false);
            return;
        }
        int n = s->ncpu;
        if (n <= 0) {
            draw_text(cr, x, y + 24.0, "Sans 9", t->dim, 0.85,
                      "No per-core data available.", false);
            return;
        }
        if (n > MON_MAX_CPUS) n = MON_MAX_CPUS;
        double gy = y + 20.0, hgt = h - 20.0;
        if (hgt < 20.0) return;
        int cols = (int)((w + 5.0) / 63.0);
        if (cols < 1) cols = 1;
        if (cols > n) cols = n;
        int rows = (n + cols - 1) / cols;
        if (rows < 1) rows = 1;
        double cw = (w - 5.0 * (cols - 1)) / cols;
        double ch = (hgt - 5.0 * (rows - 1)) / rows;
        if (ch > 64.0) ch = 64.0;
        if (ch < 18.0) ch = 18.0;
        if (cw < 10.0) return;
        cairo_save(cr);
        cairo_rectangle(cr, x - 2.0, y - 2.0, w + 4.0, h + 4.0);
        cairo_clip(cr);
        for (int i = 0; i < n; i++) {
            double pct = s->per_cpu[i];
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            int cx = i % cols, cy = i / cols;
            double tx = x + cx * (cw + 5.0), ty = gy + cy * (ch + 5.0);
            rounded_rect(cr, tx, ty, cw, ch, 5.0);
            set_color(cr, t->panel, 0.9);
            cairo_fill_preserve(cr);
            set_color(cr, t->border, 0.65);
            cairo_set_line_width(cr, 1.0);
            cairo_stroke(cr);
            double fh = (ch - 2.0) * pct / 100.0;
            if (fh > 1.0) {
                cairo_save(cr);
                rounded_rect(cr, tx + 1.0, ty + 1.0, cw - 2.0, ch - 2.0, 4.0);
                cairo_clip(cr);
                const char *col = pct >= 90 ? t->warn
                                 : pct >= 70 ? t->accent2
                                             : t->accent;
                set_color(cr, col, 0.80);
                cairo_rectangle(cr, tx + 1.0, ty + ch - 1.0 - fh, cw - 2.0, fh);
                cairo_fill(cr);
                cairo_restore(cr);
            }
            if (cw >= 34.0 && ch >= 19.0) {
                char lbl[24];
                snprintf(lbl, sizeof lbl, "C%d", i);
                draw_text(cr, tx + 6.0, ty + 3.0, "Sans Bold 7.5", t->text, 0.95,
                          lbl, false);
                if (cw >= 46.0) {
                    snprintf(lbl, sizeof lbl, "%.0f%%", pct);
                    draw_text(cr, tx + cw - 6.0, ty + 3.0, "Sans Bold 7.5",
                              t->text, 0.9, lbl, true);
                }
            }
        }
        cairo_restore(cr);
        return;
    }

    if (res == RES_MEM || res == RES_SWAP) {
        bool mem = res == RES_MEM;
        draw_text(cr, x, y, "Sans Bold 7.5", t->dim, 1.0,
                  mem ? "MEMORY COMPOSITION" : "SWAP COMPOSITION", false);
        double pct = mem ? s->mem_pct : s->swap_pct;
        const char *rc = resource_color(t, res);
        draw_comp_bar(cr, t, x, y + 20.0, w, 16.0, pct / 100.0, rc);
        char used[32], other[32];
        if (mem) {
            mon_format_bytes(s->mem_used_kb * 1024ULL, used, sizeof used);
            mon_format_bytes(s->mem_avail_kb * 1024ULL, other, sizeof other);
        } else {
            mon_format_bytes(s->swap_used_kb * 1024ULL, used, sizeof used);
            mon_format_bytes(s->swap_free_kb * 1024ULL, other, sizeof other);
        }
        char l1[96], l2[96];
        snprintf(l1, sizeof l1, "Used %s (%.1f%%)", used, pct);
        snprintf(l2, sizeof l2, mem ? "Available %s" : "Free %s", other);
        double ly = y + 46.0;
        draw_legend(cr, t, x, ly, rc, l1);
        double w1 = text_width(cr, "Sans 8.5", l1);
        draw_legend(cr, t, x + 13.0 + w1 + 20.0, ly, t->dim, l2);
        if (h > 70.0) {
            const char *hint =
                mem ? "Memory pressure stays low while Available is large."
                    : "Swap is used when physical memory is under pressure.";
            draw_text(cr, x, ly + 24.0, "Sans 7.5", t->dim, 0.75, hint, false);
        }
        return;
    }

    draw_text(cr, x, y, "Sans Bold 7.5", t->dim, 1.0, "TRAFFIC SHARE", false);
    double sum = (double)s->net_rx_bytes + (double)s->net_tx_bytes;
    double frac = sum > 0.0 ? (double)s->net_rx_bytes / sum : 0.0;
    draw_split_bar(cr, t, x, y + 20.0, w, 16.0, frac, t->good, t->accent2);
    char rx[32], tx[32], l1[96], l2[96];
    mon_format_bytes(s->net_rx_bytes, rx, sizeof rx);
    mon_format_bytes(s->net_tx_bytes, tx, sizeof tx);
    snprintf(l1, sizeof l1, "Downloaded %s", rx);
    snprintf(l2, sizeof l2, "Uploaded %s", tx);
    double ly = y + 46.0;
    draw_legend(cr, t, x, ly, t->good, l1);
    double w1 = text_width(cr, "Sans 8.5", l1);
    draw_legend(cr, t, x + 13.0 + w1 + 20.0, ly, t->accent2, l2);
    if (h > 70.0)
        draw_text(cr, x, ly + 24.0, "Sans 7.5", t->dim, 0.75,
                  "Loopback traffic is excluded; history keeps 120 samples.",
                  false);
}

static gboolean draw_perf_cb(GtkWidget *w, cairo_t *cr, gpointer data) {
    App *app = data;
    text_render_begin(cr);
    const UiTheme *t = app->theme;
    const MonSample *s = &app->sample;
    int W = gtk_widget_get_allocated_width(w);
    int H = gtk_widget_get_allocated_height(w);
    if (W < 240 || H < 220) return FALSE;

    double gap = 14.0;
    double left_w = W < 760 ? 204.0 : 228.0;
    double left_x = 2.0;
    double top = 2.0;
    double tile_gap = 10.0;
    double tile_w = left_w - left_x;
    double avail = (double)H - 4.0;
    double tile_h = (avail - 3.0 * tile_gap) / 4.0;
    if (tile_h > 92.0) tile_h = 92.0;
    if (tile_h < 60.0) tile_h = 60.0;

    for (int i = 0; i < RES_COUNT; i++) {
        double ty = top + i * (tile_h + tile_gap);
        app->perf_tiles[i].x = (int)left_x;
        app->perf_tiles[i].y = (int)ty;
        app->perf_tiles[i].width = (int)tile_w;
        app->perf_tiles[i].height = (int)tile_h;
        bool sel = i == app->perf_res;
        const char *rc = resource_color(t, i);
        rounded_rect(cr, left_x, ty, tile_w, tile_h, 12.0);
        set_color(cr, sel ? t->panel : t->card, 0.97);
        cairo_fill_preserve(cr);
        set_color(cr, sel ? rc : t->border, sel ? 0.85 : 0.8);
        cairo_set_line_width(cr, sel ? 1.4 : 1.0);
        cairo_stroke(cr);
        if (i == app->hover_tile && !sel) {
            rounded_rect(cr, left_x + 1.0, ty + 1.0, tile_w - 2.0,
                         tile_h - 2.0, 11.0);
            set_color(cr, t->text, 0.045);
            cairo_fill(cr);
        }
        if (sel) {
            rounded_rect(cr, left_x + 1.0, ty + 12.0, 3.0, tile_h - 24.0, 1.5);
            set_color(cr, rc, 0.95);
            cairo_fill(cr);
        }
        if (app->res_icons[i])
            draw_pixbuf_centered(cr, app->res_icons[i], left_x + 11.0,
                                 ty + 8.0, 18.0, 18.0);
        else {
            cairo_arc(cr, left_x + 17.0, ty + 17.0, 2.5, 0, 2.0 * MON_PI);
            set_color(cr, rc, 0.95);
            cairo_fill(cr);
        }
        draw_text(cr, left_x + 34.0, ty + 10.0, "Sans Bold 9.5", t->text, 0.95,
                  res_names[i], false);
        char vbuf[72], sbuf[96], b1[32], b2[32], b3[32];
        if (i == RES_CPU || i == RES_MEM || i == RES_SWAP) {
            double pct = i == RES_CPU ? s->cpu_pct
                         : i == RES_MEM ? s->mem_pct
                                        : s->swap_pct;
            snprintf(vbuf, sizeof vbuf, "%.1f%%", pct);
            if (i == RES_CPU)
                snprintf(sbuf, sizeof sbuf, "load %.2f %.2f %.2f", s->load[0],
                         s->load[1], s->load[2]);
            else if (i == RES_MEM) {
                mon_format_bytes(s->mem_used_kb * 1024ULL, b1, sizeof b1);
                mon_format_bytes(s->mem_total_kb * 1024ULL, b2, sizeof b2);
                snprintf(sbuf, sizeof sbuf, "%s / %s", b1, b2);
            } else {
                mon_format_bytes(s->swap_used_kb * 1024ULL, b1, sizeof b1);
                mon_format_bytes(s->swap_total_kb * 1024ULL, b2, sizeof b2);
                snprintf(sbuf, sizeof sbuf, "%s / %s", b1, b2);
            }
        } else {
            format_rate(s->net_rx_rate, b1, sizeof b1);
            format_rate(s->net_tx_rate, b2, sizeof b2);
            mon_format_bytes(s->net_rx_bytes + s->net_tx_bytes, b3, sizeof b3);
            snprintf(vbuf, sizeof vbuf, "↓ %s", b1);
            snprintf(sbuf, sizeof sbuf, "↑ %s · total %s", b2, b3);
        }
        draw_text_ellipsized(cr, left_x + 16.0, ty + 27.0, tile_w - 120.0,
                             "Sans Bold 12.5", rc, 1.0, vbuf);
        double sx = left_x + tile_w - 100.0, sy = ty + 9.0;
        double sw = 90.0, sh = tile_h - 36.0;
        if (sh < 20.0) sh = 20.0;
        draw_mini_graph(app, cr, i, sx, sy, sw, sh, rc);
        draw_text_ellipsized(cr, left_x + 16.0, ty + tile_h - 19.0,
                             tile_w - 28.0, "Sans 7.5", t->dim, 0.9, sbuf);
    }
    app->perf_tiles_valid = true;

    double right_x = left_w + gap;
    double right_w = (double)W - right_x - 2.0;
    if (right_w < 120.0) return FALSE;
    rounded_rect(cr, right_x, top, right_w, avail, 14.0);
    set_color(cr, t->card, 0.97);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    double px = right_x + 20.0, pw = right_w - 40.0;
    if (pw < 60.0) return FALSE;
    double py = top + 14.0;
    int res = app->perf_res;
    const char *rc = resource_color(t, res);

    cairo_save(cr);
    rounded_rect(cr, right_x, top, right_w, avail, 14.0);
    cairo_clip(cr);

    /* Header block. */
    draw_text(cr, px, py, "Sans Bold 14.5", t->text, 1.0, res_names[res], false);
    char sub[128];
    if (res == RES_CPU)
        snprintf(sub, sizeof sub,
                 "%d logical processors · load average and per-core view",
                 s->ncpu);
    else if (res == RES_MEM)
        snprintf(sub, sizeof sub, "Physical memory · used, available and swap");
    else if (res == RES_SWAP)
        snprintf(sub, sizeof sub, "Swap space · usage and activity");
    else
        snprintf(sub, sizeof sub,
                 "All interfaces except loopback · rx/tx history");
    draw_text_ellipsized(cr, px, py + 26.0, pw - 160.0, "Sans 8.5", t->dim, 0.95,
                         sub);
    char big[72];
    if (res == RES_NET) {
        char b1[32], b2[32];
        format_rate(s->net_rx_rate, b1, sizeof b1);
        format_rate(s->net_tx_rate, b2, sizeof b2);
        snprintf(big, sizeof big, "↓ %s", b1);
        draw_text(cr, right_x + right_w - 21.0, py - 1.0, "Sans Bold 12.5",
                  t->good, 1.0, big, true);
        snprintf(big, sizeof big, "↑ %s", b2);
        draw_text(cr, right_x + right_w - 21.0, py + 20.0, "Sans Bold 12.5",
                  t->accent2, 1.0, big, true);
    } else {
        double pct = res == RES_CPU ? s->cpu_pct
                     : res == RES_MEM ? s->mem_pct
                                      : s->swap_pct;
        snprintf(big, sizeof big, "%.1f%%", pct);
        draw_text(cr, right_x + right_w - 21.0, py - 3.0, "Sans Bold 19", rc,
                  1.0, big, true);
    }

    /* Large history graph. */
    double gy = py + 52.0;
    double stats_h = 62.0;
    double avail_below = (double)H - 14.0 - gy;
    double gh = avail_below * 0.50;
    if (gh > 280.0) gh = 280.0;
    if (gh < 110.0) gh = 110.0;
    if (gh > avail_below - stats_h - 8.0) gh = avail_below - stats_h - 8.0;
    if (gh < 60.0) gh = 60.0;
    double gx = px, gw = pw;
    rounded_rect(cr, gx, gy, gw, gh, 10.0);
    set_color(cr, t->bg, 0.55);
    cairo_fill_preserve(cr);
    set_color(cr, t->border, 0.55);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    double plot_x = gx + 12.0, plot_y = gy + 12.0;
    double plot_w = gw - 24.0, plot_h = gh - 24.0;
    if (plot_w > 20.0 && plot_h > 16.0) {
        draw_grid(cr, t, plot_x, plot_y, plot_w, plot_h);
        if (res == RES_NET) {
            double peak = net_peak(app);
            draw_curve(cr, app->net_tx_hist, app->hist_count, plot_x, plot_y,
                       plot_w, plot_h, peak, t->accent2, 2.0, 0.20);
            draw_curve(cr, app->net_rx_hist, app->hist_count, plot_x, plot_y,
                       plot_w, plot_h, peak, t->good, 2.2, 0.26);
            char pb[64], pl[96];
            format_rate(peak, pb, sizeof pb);
            snprintf(pl, sizeof pl, "peak %s", pb);
            draw_text(cr, plot_x + 6.0, plot_y + 4.0, "Sans 7.5", t->dim, 0.85,
                      pl, false);
            draw_text(cr, plot_x + plot_w - 6.0, plot_y + 4.0, "Sans 7.5",
                      t->accent2, 0.95, "tx", true);
            draw_text(cr, plot_x + plot_w - 26.0, plot_y + 4.0, "Sans 7.5",
                      t->good, 0.95, "rx", true);
        } else {
            draw_curve(cr, resource_history(app, res), app->hist_count, plot_x,
                       plot_y, plot_w, plot_h, 100.0, rc, 2.2, 0.26);
            draw_text(cr, plot_x + 6.0, plot_y + 4.0, "Sans 7.5", t->dim, 0.85,
                      "100%", false);
        }
        char last[64];
        snprintf(last, sizeof last, "last %d samples", app->hist_count);
        draw_text(cr, plot_x + plot_w - 6.0, plot_y + plot_h - 15.0, "Sans 7.5",
                  t->dim, 0.75, last, true);
    }

    double stats_y = gy + gh + 12.0;
    draw_perf_stats(app, cr, res, px, stats_y, pw, stats_h);
    double detail_y = stats_y + stats_h + 12.0;
    double detail_h = (double)H - 14.0 - detail_y;
    if (detail_h > 16.0) draw_perf_details(app, cr, res, px, detail_y, pw,
                                            detail_h);
    cairo_restore(cr);
    return FALSE;
}

static gboolean perf_press_cb(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    App *app = data;
    if (ev->type != GDK_BUTTON_PRESS || ev->button != 1) return FALSE;
    gtk_widget_grab_focus(w);
    if (!app->perf_tiles_valid) return TRUE;
    for (int i = 0; i < RES_COUNT; i++) {
        GdkRectangle *r = &app->perf_tiles[i];
        if (ev->x >= r->x && ev->x < r->x + r->width && ev->y >= r->y &&
            ev->y < r->y + r->height) {
            if (app->perf_res != i) {
                app->perf_res = i;
                gtk_widget_queue_draw(app->perf_area);
            }
            break;
        }
    }
    return TRUE;
}

static int tile_at_point(App *app, double x, double y) {
    if (!app->perf_tiles_valid) return -1;
    for (int i = 0; i < RES_COUNT; i++) {
        GdkRectangle *r = &app->perf_tiles[i];
        if (x >= r->x && x < r->x + r->width && y >= r->y &&
            y < r->y + r->height)
            return i;
    }
    return -1;
}

static gboolean perf_motion_cb(GtkWidget *w, GdkEventMotion *ev,
                               gpointer data) {
    App *app = data;
    int t = tile_at_point(app, ev->x, ev->y);
    if (t != app->hover_tile) {
        app->hover_tile = t;
        gtk_widget_queue_draw(w);
    }
    set_widget_cursor(w, t >= 0);
    return FALSE;
}

static gboolean perf_leave_cb(GtkWidget *w, GdkEventCrossing *ev,
                              gpointer data) {
    (void)ev;
    App *app = data;
    if (app->hover_tile != -1) {
        app->hover_tile = -1;
        gtk_widget_queue_draw(w);
    }
    set_widget_cursor(w, false);
    return FALSE;
}

/* ---------- sampling, status, prefs callbacks ---------- */

static void push_history(App *app, double *hist, double value) {
    if (app->hist_count < HIST_LEN) {
        hist[app->hist_count] = value;
    } else {
        memmove(hist, hist + 1, (HIST_LEN - 1) * sizeof *hist);
        hist[HIST_LEN - 1] = value;
    }
}

static void update_side_stats(App *app) {
    if (!app->side_stats) return;
    char buf[320];
    if (!app->have_sample) {
        snprintf(buf, sizeof buf, "Waiting for /proc…");
    } else {
        const MonSample *s = &app->sample;
        char rx[32], tx[32];
        format_rate(s->net_rx_rate, rx, sizeof rx);
        format_rate(s->net_tx_rate, tx, sizeof tx);
        snprintf(buf, sizeof buf,
                 "CPU   %.1f%%\nMEM   %.1f%%\nSWAP  %.1f%%\nRX    %s\nTX    %s\n"
                 "PROC  %llu\nTRACK %d\nCORES %d",
                 s->cpu_pct, s->mem_pct, s->swap_pct, rx, tx, s->procs,
                 s->ntop, s->ncpu);
    }
    gtk_label_set_text(GTK_LABEL(app->side_stats), buf);
}

static void update_mesh_label(App *app) {
    if (!app->mesh_label) return;
    MonMesh mesh;
    mon_mesh_load(&mesh);
    char *summary = mon_mesh_summary(&mesh);
    char *details = mon_mesh_details(&mesh);
    if (summary && summary[0]) {
        gtk_label_set_text(GTK_LABEL(app->mesh_label), summary);
        gtk_widget_set_tooltip_text(app->mesh_label, details);
    } else {
        gtk_label_set_text(GTK_LABEL(app->mesh_label),
                           "No other ATLAS nodes running.");
        gtk_widget_set_tooltip_text(app->mesh_label, NULL);
    }
    g_free(summary);
    g_free(details);
}

static void update_status_label(App *app) {
    if (!app->status_label) return;
    char buf[240];
    if (app->last_error[0]) {
        snprintf(buf, sizeof buf, "Sample failed: %s", app->last_error);
    } else if (app->paused) {
        snprintf(buf, sizeof buf, "Paused — press Space to resume.");
    } else if (app->filter[0] && app->have_sample) {
        snprintf(buf, sizeof buf, "Filter: %d of %d tracked processes match.",
                 app->nmatches, app->sample.ntop);
    } else {
        snprintf(buf, sizeof buf, "Sampling /proc every %d ms.", 
                 app->prefs.refresh_ms);
    }
    gtk_label_set_text(GTK_LABEL(app->status_label), buf);
}

static void update_live_pill(App *app) {
    if (!app->live_pill) return;
    GtkStyleContext *sc = gtk_widget_get_style_context(app->live_pill);
    if (app->paused) gtk_style_context_add_class(sc, "mon-live-paused");
    else gtk_style_context_remove_class(sc, "mon-live-paused");
    gtk_label_set_text(GTK_LABEL(app->live_pill),
                       app->paused ? "●  PAUSED" : "●  LIVE");
}

static void do_sample(App *app) {
    char err[256] = "";
    if (mon_sample(&app->state, NULL, &app->sample, err, sizeof err) != 0) {
        g_strlcpy(app->last_error, err[0] ? err : "unknown error",
                  sizeof app->last_error);
        update_status_label(app);
        return;
    }
    app->last_error[0] = '\0';
    app->have_sample = true;
    push_history(app, app->cpu_hist, app->sample.cpu_pct);
    push_history(app, app->mem_hist, app->sample.mem_pct);
    push_history(app, app->swap_hist, app->sample.swap_pct);
    push_history(app, app->net_rx_hist, app->sample.net_rx_rate);
    push_history(app, app->net_tx_hist, app->sample.net_tx_rate);
    if (app->hist_count < HIST_LEN) app->hist_count++;
    app->sample_count++;
    rebuild_matches(app);
    update_side_stats(app);
    update_detail(app);
    update_status_label(app);
    gtk_widget_queue_draw(app->proc_area);
    gtk_widget_queue_draw(app->perf_area);
    mon_status_write(&app->sample, app->paused ? "paused" : "live");
    if (app->sample_count % 5 == 0) update_mesh_label(app);
}

static void start_timer(App *app);

static gboolean first_tick_cb(gpointer data) {
    App *app = data;
    app->first_id = 0;
    if (app->destroyed) return G_SOURCE_REMOVE;
    update_mesh_label(app);
    do_sample(app);
    if (!app->paused) start_timer(app);
    return G_SOURCE_REMOVE;
}

/* Hidden, minimized or withdrawn windows need no sampling or redraws. */
static bool window_needs_sample(const App *app) {
    if (!app->window) return false;
    if (!gtk_widget_get_visible(app->window) ||
        !gtk_widget_get_mapped(app->window))
        return false;
    GdkWindow *gw = gtk_widget_get_window(app->window);
    if (gw &&
        (gdk_window_get_state(gw) &
         (GDK_WINDOW_STATE_ICONIFIED | GDK_WINDOW_STATE_WITHDRAWN)))
        return false;
    return true;
}

static gboolean timer_cb(gpointer data) {
    App *app = data;
    if (app->destroyed) return G_SOURCE_REMOVE;
    if (!app->paused && window_needs_sample(app)) do_sample(app);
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
    update_live_pill(app);
    if (app->paused) {
        if (app->have_sample) mon_status_write(&app->sample, "paused");
        update_status_label(app);
        update_mesh_label(app);
    } else {
        app->last_error[0] = '\0';
        update_mesh_label(app);
        do_sample(app);
    }
}

static gboolean focus_cb(GtkWidget *widget, GdkEventFocus *ev, gpointer data) {
    (void)widget;
    (void)ev;
    App *app = data;
    update_mesh_label(app);
    return FALSE;
}

static void prefs_changed(App *app) {
    prefs_save(&app->prefs);
    app->theme = &themes[app->prefs.theme];
    apply_theme_css(app);
    mon_update_blur_region(app);
    start_timer(app);
    if (app->have_sample) {
        rebuild_matches(app);
        update_side_stats(app);
        update_detail(app);
    }
    update_status_label(app);
    update_mesh_label(app);
    update_live_pill(app);
    if (app->window) gtk_widget_queue_draw(app->window);
    if (app->proc_area) gtk_widget_queue_draw(app->proc_area);
    if (app->perf_area) gtk_widget_queue_draw(app->perf_area);
    if (app->logo_area) gtk_widget_queue_draw(app->logo_area);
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

static void set_pct_label(GtkWidget *label, int value) {
    if (!label) return;
    char buf[16];
    snprintf(buf, sizeof buf, "%d%%", value);
    gtk_label_set_text(GTK_LABEL(label), buf);
}

static void header_tr_changed(GtkRange *range, gpointer data) {
    App *app = data;
    int v = (int)(gtk_range_get_value(range) + 0.5);
    set_pct_label(app->header_tr_value, v);
    if (app->prefs.header_transparency == v) return;
    app->prefs.header_transparency = clamp_transparency(v);
    prefs_changed(app);
}

static void sidebar_tr_changed(GtkRange *range, gpointer data) {
    App *app = data;
    int v = (int)(gtk_range_get_value(range) + 0.5);
    set_pct_label(app->sidebar_tr_value, v);
    if (app->prefs.sidebar_transparency == v) return;
    app->prefs.sidebar_transparency = clamp_transparency(v);
    prefs_changed(app);
}

static void header_blur_toggled(GtkToggleButton *btn, gpointer data) {
    App *app = data;
    bool active = gtk_toggle_button_get_active(btn);
    if (app->prefs.header_blur == active) return;
    app->prefs.header_blur = active;
    prefs_changed(app);
}

static void sidebar_blur_toggled(GtkToggleButton *btn, gpointer data) {
    App *app = data;
    bool active = gtk_toggle_button_get_active(btn);
    if (app->prefs.sidebar_blur == active) return;
    app->prefs.sidebar_blur = active;
    prefs_changed(app);
}

static GtkWidget *make_pct_scale(App *app, int value, GtkWidget **value_label,
                                 GCallback cb) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL,
                                                0, 80, 5);
    gtk_range_set_value(GTK_RANGE(scale), value);
    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_widget_set_tooltip_text(scale,
                                "Panel transparency (needs a compositor)");
    g_signal_connect(scale, "value-changed", cb, app);
    GtkWidget *lbl = make_label("", "mon-pref-dim", 1.0f);
    set_pct_label(lbl, value);
    gtk_widget_set_size_request(lbl, 42, -1);
    gtk_box_pack_start(GTK_BOX(row), scale, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), lbl, FALSE, FALSE, 0);
    *value_label = lbl;
    return row;
}

static void add_pref_row(GtkWidget *box, const char *title, GtkWidget *widget) {
    GtkWidget *l = make_label(title, "mon-pref-dim", 0.0f);
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), widget, FALSE, FALSE, 0);
}

static void prefs_clicked(GtkButton *btn, gpointer data) {
    App *app = data;
    GtkWidget *pop = app->prefs_pop;
    if (!pop) return;
    if (gtk_widget_get_visible(pop)) {
        gtk_popover_popdown(GTK_POPOVER(pop));
        return;
    }
    gtk_popover_set_relative_to(GTK_POPOVER(pop), GTK_WIDGET(btn));
    gtk_popover_popup(GTK_POPOVER(pop));
}

static GtkWidget *build_prefs_popover(App *app) {
    GtkWidget *pop = gtk_popover_new(NULL);
    add_class(pop, "mon-pop");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    add_class(box, "mon-pop-panel");
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_widget_set_size_request(box, 264, -1);
    GtkWidget *title = gtk_label_new("Preferences");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    add_class(title, "mon-pref-title");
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

    add_pref_row(box, "Header transparency",
                 make_pct_scale(app, app->prefs.header_transparency,
                                &app->header_tr_value,
                                G_CALLBACK(header_tr_changed)));
    app->header_blur_check = gtk_check_button_new_with_label(
        "Blur behind header");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->header_blur_check),
                                 app->prefs.header_blur);
    g_signal_connect(app->header_blur_check, "toggled",
                     G_CALLBACK(header_blur_toggled), app);
    gtk_box_pack_start(GTK_BOX(box), app->header_blur_check, FALSE, FALSE, 0);

    add_pref_row(box, "Sidebar transparency",
                 make_pct_scale(app, app->prefs.sidebar_transparency,
                                &app->sidebar_tr_value,
                                G_CALLBACK(sidebar_tr_changed)));
    app->sidebar_blur_check = gtk_check_button_new_with_label(
        "Blur behind sidebar");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->sidebar_blur_check),
                                 app->prefs.sidebar_blur);
    g_signal_connect(app->sidebar_blur_check, "toggled",
                     G_CALLBACK(sidebar_blur_toggled), app);
    gtk_box_pack_start(GTK_BOX(box), app->sidebar_blur_check, FALSE, FALSE, 0);

    if (!app->glass) {
        GtkWidget *noglass = make_label(
            "Glass effects are off: no compositing manager or RGBA visual "
            "is available on this display.",
            "mon-pref-dim", 0.0f);
        gtk_label_set_line_wrap(GTK_LABEL(noglass), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(noglass), 32);
        gtk_box_pack_start(GTK_BOX(box), noglass, FALSE, FALSE, 2);
    }

    GtkWidget *hint = make_label(
        "Type to search processes by name, PID or command line. "
        "Shortcuts: Ctrl+F search, Space pause, Delete end task, Ctrl+Q quit.",
        "mon-pref-dim", 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(hint), 30);
    gtk_box_pack_start(GTK_BOX(box), hint, FALSE, FALSE, 4);
    gtk_widget_show_all(box);
    gtk_container_add(GTK_CONTAINER(pop), box);
    return pop;
}

/* ---------- filter, navigation, keys ---------- */

static void filter_changed(GtkSearchEntry *entry, gpointer data) {
    App *app = data;
    const char *text = gtk_entry_get_text(GTK_ENTRY(entry));
    g_strlcpy(app->filter, text ? text : "", sizeof app->filter);
    if (app->have_sample) rebuild_matches(app);
    update_detail(app);
    update_status_label(app);
    gtk_widget_queue_draw(app->proc_area);
}

static void clear_filter(App *app) {
    if (app->search_entry) {
        GtkEntry *e = GTK_ENTRY(app->search_entry);
        if (gtk_entry_get_text(e)[0]) gtk_entry_set_text(e, "");
    }
    app->filter[0] = '\0';
    if (app->have_sample) rebuild_matches(app);
    update_detail(app);
    update_status_label(app);
    gtk_widget_queue_draw(app->proc_area);
}

static void filter_stop(GtkSearchEntry *entry, gpointer data) {
    (void)entry;
    App *app = data;
    clear_filter(app);
    if (app->page == PAGE_PROC && app->proc_area)
        gtk_widget_grab_focus(app->proc_area);
}

static void update_nav_styles(App *app) {
    if (!app->nav_proc || !app->nav_perf) return;
    GtkStyleContext *p = gtk_widget_get_style_context(app->nav_proc);
    GtkStyleContext *f = gtk_widget_get_style_context(app->nav_perf);
    if (app->page == PAGE_PROC) {
        gtk_style_context_add_class(p, "active");
        gtk_style_context_remove_class(f, "active");
    } else {
        gtk_style_context_add_class(f, "active");
        gtk_style_context_remove_class(p, "active");
    }
}

static void set_page(App *app, int page) {
    if (!app->stack) return;
    app->page = page;
    gtk_stack_set_visible_child_name(GTK_STACK(app->stack),
                                     page == PAGE_PROC ? "proc" : "perf");
    gtk_stack_set_visible_child_name(GTK_STACK(app->title_stack),
                                     page == PAGE_PROC ? "search" : "title");
    update_nav_styles(app);
    if (page == PAGE_PROC && app->proc_area)
        gtk_widget_grab_focus(app->proc_area);
    else if (app->perf_area)
        gtk_widget_grab_focus(app->perf_area);
}

static void nav_clicked(GtkButton *btn, gpointer data) {
    App *app = data;
    int page = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "page"));
    set_page(app, page);
}

static void select_resource(App *app, int delta) {
    app->perf_res = (app->perf_res + delta + RES_COUNT) % RES_COUNT;
    gtk_widget_queue_draw(app->perf_area);
}

/* Focus the search field and feed it the first typed character, so typing
 * anywhere on the process list filters immediately (Task-Manager style). */
static void type_into_search(App *app, const char *text) {
    if (!app->search_entry || !text || !text[0]) return;
    gtk_widget_grab_focus(app->search_entry);
    GtkEditable *e = GTK_EDITABLE(app->search_entry);
    int pos = (int)strlen(gtk_entry_get_text(GTK_ENTRY(e)));
    gtk_editable_insert_text(e, text, -1, &pos);
    gtk_editable_set_position(e, -1);
}

static bool is_search_char(const GdkEventKey *ev) {
    if (!ev || !ev->string || !ev->string[0]) return false;
    unsigned char c = (unsigned char)ev->string[0];
    if (c < 0x20 || c == 0x7f) return false;
    if (ev->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return false;
    return true;
}

static gboolean key_cb(GtkWidget *widget, GdkEventKey *ev, gpointer data) {
    (void)widget;
    App *app = data;
    if (ev->state & GDK_CONTROL_MASK) {
        if (ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_Q) {
            gtk_widget_destroy(app->window);
            return TRUE;
        }
        if (ev->keyval == GDK_KEY_f || ev->keyval == GDK_KEY_F) {
            if (app->page != PAGE_PROC) set_page(app, PAGE_PROC);
            gtk_widget_grab_focus(app->search_entry);
            return TRUE;
        }
        return FALSE;
    }
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(app->window));
    if (focus && focus == app->search_entry) return FALSE;

    if (app->page == PAGE_PERF) {
        switch (ev->keyval) {
        case GDK_KEY_Left:
        case GDK_KEY_Up:
        case GDK_KEY_KP_Left:
        case GDK_KEY_KP_Up:
            select_resource(app, -1);
            return TRUE;
        case GDK_KEY_Right:
        case GDK_KEY_Down:
        case GDK_KEY_KP_Right:
        case GDK_KEY_KP_Down:
            select_resource(app, 1);
            return TRUE;
        case GDK_KEY_f:
        case GDK_KEY_F:
            set_page(app, PAGE_PROC);
            type_into_search(app, "f");
            return TRUE;
        case GDK_KEY_slash:
            set_page(app, PAGE_PROC);
            type_into_search(app, "/");
            return TRUE;
        case GDK_KEY_space:
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->pause_btn),
                                         !app->paused);
            return TRUE;
        case GDK_KEY_Escape:
            set_page(app, PAGE_PROC);
            return TRUE;
        default:
            if (is_search_char(ev)) {
                set_page(app, PAGE_PROC);
                type_into_search(app, ev->string);
                return TRUE;
            }
            return FALSE;
        }
    }

    switch (ev->keyval) {
    case GDK_KEY_space:
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->pause_btn),
                                     !app->paused);
        return TRUE;
    case GDK_KEY_f:
    case GDK_KEY_F:
        type_into_search(app, "f");
        return TRUE;
    case GDK_KEY_slash:
        type_into_search(app, "/");
        return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
        move_selection(app, -1, false);
        return TRUE;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
        move_selection(app, 1, false);
        return TRUE;
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up:
        move_selection(app, -1, true);
        return TRUE;
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down:
        move_selection(app, 1, true);
        return TRUE;
    case GDK_KEY_Home:
        jump_selection(app, false);
        return TRUE;
    case GDK_KEY_End:
        jump_selection(app, true);
        return TRUE;
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
        if (app->end_btn &&
            gtk_widget_get_sensitive(app->end_btn))
            gtk_button_clicked(GTK_BUTTON(app->end_btn));
        return TRUE;
    case GDK_KEY_Escape:
        if (app->filter[0]) clear_filter(app);
        return TRUE;
    default:
        if (is_search_char(ev)) {
            type_into_search(app, ev->string);
            return TRUE;
        }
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
    if (app->first_id) {
        g_source_remove(app->first_id);
        app->first_id = 0;
    }
    if (app->resample_id) {
        g_source_remove(app->resample_id);
        app->resample_id = 0;
    }
    mon_status_remove();
    mon_state_destroy(&app->state);
    if (app->css) {
        g_object_unref(app->css);
        app->css = NULL;
    }
    if (app->icon_cache) {
        g_hash_table_destroy(app->icon_cache);
        app->icon_cache = NULL;
    }
    for (int i = 0; i < RES_COUNT; i++) {
        if (app->res_icons[i]) {
            g_object_unref(app->res_icons[i]);
            app->res_icons[i] = NULL;
        }
    }
    gtk_main_quit();
}

static GtkWidget *make_nav_button(const char *label, const char *icon,
                                  int page) {
    GtkWidget *btn = gtk_button_new();
    add_class(btn, "mon-nav");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
    gtk_widget_set_valign(img, GTK_ALIGN_CENTER);
    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), lbl, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(btn), box);
    g_object_set_data(G_OBJECT(btn), "page", GINT_TO_POINTER(page));
    return btn;
}

/* ---------- window ---------- */

int monitor_ui_run(void) {
    if (!gtk_init_check(NULL, NULL)) {
        fprintf(stderr, "atlas-monitor: could not open display\n");
        return 1;
    }
    App *app = &g_app;
    memset(app, 0, sizeof *app);
    /* Only use an RGBA translucent window when a compositing manager and an
     * RGBA visual exist; otherwise stay opaque. ATLAS_MONITOR_OPAQUE=1 forces
     * the opaque look. */
    GdkScreen *screen = gdk_screen_get_default();
    GdkVisual *rgba_visual = gdk_screen_get_rgba_visual(screen);
    const char *force_opaque = getenv("ATLAS_MONITOR_OPAQUE");
    const char *force_glass = getenv("ATLAS_MONITOR_GLASS");
    app->glass = rgba_visual != NULL &&
                 !(force_opaque && force_opaque[0] == '1') &&
                 ((force_glass && force_glass[0] == '1') ||
                  gdk_screen_is_composited(screen));
    mon_state_init(&app->state);
    app->hover_row = -1;
    app->hover_col = -1;
    app->hover_tile = -1;
    app->icon_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free,
                                            icon_cache_value_free);
    prefs_load(&app->prefs);
    app->theme = &themes[app->prefs.theme];
    app->css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(app->css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    apply_theme_css(app);

    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    if (app->glass) {
        gtk_widget_set_visual(app->window, rgba_visual);
        gtk_widget_set_app_paintable(app->window, TRUE);
    }
    add_class(app->window, "mon-window");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1120, 760);
    gtk_window_set_icon_name(GTK_WINDOW(app->window), "atlas-monitor");
    GdkGeometry geo;
    memset(&geo, 0, sizeof geo);
    geo.min_width = 860;
    geo.min_height = 560;
    gtk_window_set_geometry_hints(GTK_WINDOW(app->window), NULL, &geo,
                                  GDK_HINT_MIN_SIZE);
    g_signal_connect(app->window, "destroy", G_CALLBACK(on_destroy), app);
    g_signal_connect(app->window, "key-press-event", G_CALLBACK(key_cb), app);
    g_signal_connect(app->window, "focus-in-event", G_CALLBACK(focus_cb), app);

    app->prefs_pop = build_prefs_popover(app);

    /* Custom ATLAS top bar (not the usual menu/tab strip). */
    GtkWidget *header = gtk_header_bar_new();
    add_class(header, "mon-header");
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(header), TRUE);
    app->header = header;

    GtkWidget *brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    gtk_widget_set_valign(brand, GTK_ALIGN_CENTER);
    app->logo_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(app->logo_area, 26, 26);
    gtk_widget_set_valign(app->logo_area, GTK_ALIGN_CENTER);
    g_signal_connect(app->logo_area, "draw", G_CALLBACK(draw_logo_cb), app);
    gtk_box_pack_start(GTK_BOX(brand), app->logo_area, FALSE, FALSE, 0);
    GtkWidget *btext = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(btext, GTK_ALIGN_CENTER);
    GtkWidget *b1 = make_label("Orion", "mon-brand", 0.0f);
    GtkWidget *b2 = make_label("ATLAS", "mon-brand-sub", 0.0f);
    gtk_box_pack_start(GTK_BOX(btext), b1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btext), b2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(brand), btext, FALSE, FALSE, 0);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), brand);

    app->live_pill = make_label("●  LIVE", "mon-live", 0.5f);
    gtk_widget_set_valign(app->live_pill, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(app->live_pill, 8);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), app->live_pill);

    app->title_stack = gtk_stack_new();
    gtk_widget_set_valign(app->title_stack, GTK_ALIGN_CENTER);
    app->search_entry = gtk_search_entry_new();
    add_class(app->search_entry, "mon-search");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->search_entry),
                                   "Search processes — name, PID or command");
    gtk_entry_set_width_chars(GTK_ENTRY(app->search_entry), 34);
    gtk_entry_set_max_length(GTK_ENTRY(app->search_entry), 96);
    gtk_widget_set_size_request(app->search_entry, 360, -1);
    gtk_widget_set_valign(app->search_entry, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(app->search_entry,
                                "Filter the process list (Esc clears it)");
    g_signal_connect(app->search_entry, "search-changed",
                     G_CALLBACK(filter_changed), app);
    g_signal_connect(app->search_entry, "stop-search",
                     G_CALLBACK(filter_stop), app);
    app->page_title_label = make_label("PERFORMANCE", "mon-page-pill", 0.5f);
    gtk_widget_set_valign(app->page_title_label, GTK_ALIGN_CENTER);
    gtk_stack_add_named(GTK_STACK(app->title_stack), app->search_entry,
                        "search");
    gtk_stack_add_named(GTK_STACK(app->title_stack), app->page_title_label,
                        "title");
    gtk_stack_set_visible_child_name(GTK_STACK(app->title_stack), "search");
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(header), app->title_stack);

    app->pause_btn = gtk_toggle_button_new_with_label("Pause");
    add_class(app->pause_btn, "mon-btn");
    gtk_widget_set_valign(app->pause_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(app->pause_btn, "Pause sampling (Space)");
    g_signal_connect(app->pause_btn, "toggled", G_CALLBACK(pause_toggled), app);

    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), app->pause_btn);
    gtk_window_set_titlebar(GTK_WINDOW(app->window), header);
    gtk_window_set_title(GTK_WINDOW(app->window), "Orion");

    /* Sidebar. */
    GtkWidget *sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    add_class(sidebar, "mon-sidebar");
    app->sidebar = sidebar;
    gtk_widget_set_size_request(sidebar, 196, -1);
    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(inner, 12);
    gtk_widget_set_margin_end(inner, 12);
    gtk_widget_set_margin_top(inner, 12);
    gtk_widget_set_margin_bottom(inner, 10);
    gtk_box_pack_start(GTK_BOX(sidebar), inner, TRUE, TRUE, 0);

    gtk_box_pack_start(GTK_BOX(inner),
                       make_label("NAVIGATION", "mon-side-caption", 0.0f), FALSE,
                       FALSE, 0);
    app->nav_proc = make_nav_button("Processes", "view-list-symbolic", PAGE_PROC);
    app->nav_perf = make_nav_button("Performance",
                                    "utilities-system-monitor-symbolic",
                                    PAGE_PERF);
    g_signal_connect(app->nav_proc, "clicked", G_CALLBACK(nav_clicked), app);
    g_signal_connect(app->nav_perf, "clicked", G_CALLBACK(nav_clicked), app);
    gtk_box_pack_start(GTK_BOX(inner), app->nav_proc, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(inner), app->nav_perf, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    add_class(sep, "mon-sep");
    gtk_widget_set_size_request(sep, -1, 1);
    gtk_widget_set_margin_top(sep, 2);
    gtk_widget_set_margin_bottom(sep, 2);
    gtk_box_pack_start(GTK_BOX(inner), sep, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(inner),
                       make_label("ACTIVITY", "mon-side-caption", 0.0f), FALSE,
                       FALSE, 0);
    app->side_stats = make_label("Waiting for /proc…", "mon-side-stats", 0.0f);
    gtk_label_set_justify(GTK_LABEL(app->side_stats), GTK_JUSTIFY_LEFT);
    gtk_box_pack_start(GTK_BOX(inner), app->side_stats, FALSE, FALSE, 0);

    gtk_box_pack_start(GTK_BOX(inner),
                       make_label("ATLAS MESH", "mon-side-caption", 0.0f),
                       FALSE, FALSE, 2);
    app->mesh_label = make_label("Checking mesh…", "mon-side-small", 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(app->mesh_label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(app->mesh_label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(app->mesh_label), 22);
    gtk_box_pack_start(GTK_BOX(inner), app->mesh_label, FALSE, FALSE, 0);

    /* Bottom cluster: status, version, then a Settings button like the
     * reference layout (opens the same Preferences popover). */
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    app->status_label = make_label("", "mon-side-dim", 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(app->status_label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(app->status_label),
                                 PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(app->status_label), 22);
    gtk_label_set_xalign(GTK_LABEL(app->status_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(bottom), app->status_label, FALSE, FALSE, 0);
    char *ver = g_strdup_printf("Orion v%s · C99 · GTK3 · /proc",
                                MON_VERSION);
    GtkWidget *ver_label = make_label(ver, "mon-side-dim", 0.0f);
    g_free(ver);
    gtk_label_set_line_wrap(GTK_LABEL(ver_label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(ver_label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(ver_label), 22);
    gtk_label_set_xalign(GTK_LABEL(ver_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(bottom), ver_label, FALSE, FALSE, 0);

    GtkWidget *sep2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    add_class(sep2, "mon-sep");
    gtk_widget_set_size_request(sep2, -1, 1);
    gtk_box_pack_start(GTK_BOX(bottom), sep2, FALSE, FALSE, 2);

    app->prefs_btn = gtk_button_new();
    add_class(app->prefs_btn, "mon-settings");
    GtkWidget *sbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    GtkWidget *simg = gtk_image_new_from_icon_name(
        "preferences-system-symbolic", GTK_ICON_SIZE_MENU);
    gtk_widget_set_valign(simg, GTK_ALIGN_CENTER);
    GtkWidget *slbl = gtk_label_new("Settings");
    gtk_label_set_xalign(GTK_LABEL(slbl), 0.0f);
    gtk_box_pack_start(GTK_BOX(sbox), simg, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sbox), slbl, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(app->prefs_btn), sbox);
    gtk_widget_set_tooltip_text(app->prefs_btn,
                                "Preferences: refresh rate, theme, per-core panel");
    g_signal_connect(app->prefs_btn, "clicked",
                     G_CALLBACK(prefs_clicked), app);
    gtk_box_pack_start(GTK_BOX(bottom), app->prefs_btn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(inner), bottom, FALSE, FALSE, 0);

    /* Pages. */
    app->stack = gtk_stack_new();
    add_class(app->stack, "mon-content");
    gtk_stack_set_transition_type(GTK_STACK(app->stack),
                                  GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_transition_duration(GTK_STACK(app->stack), 220);
    gtk_widget_set_hexpand(app->stack, TRUE);
    gtk_widget_set_vexpand(app->stack, TRUE);

    GtkWidget *proc_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(proc_page, 14);
    gtk_widget_set_margin_end(proc_page, 14);
    gtk_widget_set_margin_top(proc_page, 12);
    gtk_widget_set_margin_bottom(proc_page, 12);
    app->proc_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(app->proc_area, TRUE);
    gtk_widget_set_vexpand(app->proc_area, TRUE);
    gtk_widget_set_can_focus(app->proc_area, TRUE);
    gtk_widget_add_events(app->proc_area,
                          GDK_BUTTON_PRESS_MASK | GDK_SCROLL_MASK |
                              GDK_SMOOTH_SCROLL_MASK |
                              GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(app->proc_area, "draw", G_CALLBACK(draw_proc_cb), app);
    g_signal_connect(app->proc_area, "button-press-event",
                     G_CALLBACK(proc_press_cb), app);
    g_signal_connect(app->proc_area, "scroll-event",
                     G_CALLBACK(proc_scroll_cb), app);
    g_signal_connect(app->proc_area, "motion-notify-event",
                     G_CALLBACK(proc_motion_cb), app);
    g_signal_connect(app->proc_area, "leave-notify-event",
                     G_CALLBACK(proc_leave_cb), app);
    gtk_box_pack_start(GTK_BOX(proc_page), app->proc_area, TRUE, TRUE, 0);

    GtkWidget *detail_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    app->detail_label = gtk_label_new("Waiting for the first /proc sample...");
    add_class(app->detail_label, "mon-detail");
    gtk_label_set_xalign(GTK_LABEL(app->detail_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(app->detail_label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(app->detail_label, TRUE);
    gtk_box_pack_start(GTK_BOX(detail_row), app->detail_label, TRUE, TRUE, 0);
    app->end_btn = gtk_button_new_with_label("End task");
    add_class(app->end_btn, "mon-danger");
    gtk_widget_set_tooltip_text(app->end_btn,
                                "Send SIGTERM to the selected process (Delete)");
    gtk_widget_set_sensitive(app->end_btn, FALSE);
    g_signal_connect(app->end_btn, "clicked", G_CALLBACK(end_task_clicked), app);
    gtk_box_pack_end(GTK_BOX(detail_row), app->end_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(proc_page), detail_row, FALSE, FALSE, 0);
    gtk_stack_add_named(GTK_STACK(app->stack), proc_page, "proc");

    GtkWidget *perf_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(perf_page, 14);
    gtk_widget_set_margin_end(perf_page, 14);
    gtk_widget_set_margin_top(perf_page, 12);
    gtk_widget_set_margin_bottom(perf_page, 12);
    app->perf_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(app->perf_area, TRUE);
    gtk_widget_set_vexpand(app->perf_area, TRUE);
    gtk_widget_set_can_focus(app->perf_area, TRUE);
    gtk_widget_add_events(app->perf_area,
                          GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK |
                              GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(app->perf_area, "draw", G_CALLBACK(draw_perf_cb), app);
    g_signal_connect(app->perf_area, "button-press-event",
                     G_CALLBACK(perf_press_cb), app);
    g_signal_connect(app->perf_area, "motion-notify-event",
                     G_CALLBACK(perf_motion_cb), app);
    g_signal_connect(app->perf_area, "leave-notify-event",
                     G_CALLBACK(perf_leave_cb), app);
    gtk_box_pack_start(GTK_BOX(perf_page), app->perf_area, TRUE, TRUE, 0);
    gtk_stack_add_named(GTK_STACK(app->stack), perf_page, "perf");
    gtk_stack_set_visible_child_name(GTK_STACK(app->stack), "proc");

    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    app->content = content;
    gtk_box_pack_start(GTK_BOX(content), sidebar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), app->stack, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(app->window), content);

    gtk_widget_show_all(app->window);
    g_signal_connect(app->window, "size-allocate",
                     G_CALLBACK(window_size_allocate_cb), app);
    mon_update_blur_region(app);
    app->page = PAGE_PROC;
    update_nav_styles(app);
    gtk_stack_set_visible_child_name(GTK_STACK(app->title_stack), "search");
    gtk_widget_grab_focus(app->proc_area);

    update_live_pill(app);
    update_status_label(app);
    update_side_stats(app);
    update_detail(app);
    /* Let GTK map and paint the window first; the first /proc sample and
     * mesh read run right after on the main loop instead of blocking the
     * window from appearing. */
    app->first_id = g_timeout_add(30, first_tick_cb, app);
    gtk_main();
    return 0;
}
