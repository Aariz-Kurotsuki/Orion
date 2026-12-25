#include "core/mesh.h"
#include "core/monitor.h"
#include "core/report.h"
#include "core/status.h"
#include "ui/monitor_ui.h"

#include <stdio.h>
#include <string.h>

#ifndef MON_VERSION
#define MON_VERSION "0.1.0"
#endif

static void print_help(const char *prog) {
    printf("Orion (atlas-monitor) %s — system monitor for the ATLAS desktop\n"
           "Usage: %s [options]\n\n"
           "Options:\n"
           "  --ui               open the live monitor window\n"
           "  --json             print one sample as JSON\n"
           "  --status [--json]  print the published ATLAS status JSON\n"
           "  --mesh [--json]    print sibling ATLAS constellation nodes\n"
           "  --version          print version\n"
           "  --help             show this help\n",
           MON_VERSION, prog);
}

int main(int argc, char **argv) {
    bool json = false, ui = false, status = false, mesh = false;
    bool version = false, help = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--ui") == 0)
            ui = true;
        else if (strcmp(a, "--json") == 0)
            json = true;
        else if (strcmp(a, "--status") == 0)
            status = true;
        else if (strcmp(a, "--mesh") == 0)
            mesh = true;
        else if (strcmp(a, "--version") == 0)
            version = true;
        else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0)
            help = true;
        else {
            fprintf(stderr, "atlas-monitor: unknown option %s\n", a);
            return 2;
        }
    }
    if (help) {
        print_help(argv[0]);
        return 0;
    }
    if (version) {
        printf("Orion %s (atlas-monitor)\n", MON_VERSION);
        return 0;
    }
    if (status) return mon_status_print_json();
    if (mesh) return mon_mesh_print(json);
    if (ui) {
        if (json) {
            fprintf(stderr, "atlas-monitor: --ui and --json cannot be combined\n");
            return 2;
        }
        return monitor_ui_run();
    }

    MonState state;
    mon_state_init(&state);
    MonSample sample;
    char err[256] = "";
    if (mon_sample(&state, NULL, &sample, err, sizeof err) != 0) {
        fprintf(stderr, "atlas-monitor: %s\n",
                err[0] ? err : "could not read /proc");
        mon_state_destroy(&state);
        return 1;
    }
    if (json)
        mon_report_json(&sample, stdout);
    else
        mon_report_text(&sample, stdout);
    mon_state_destroy(&state);
    return 0;
}
