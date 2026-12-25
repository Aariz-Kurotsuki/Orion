#include "ui/monitor_ui.h"

#include <stdio.h>

int monitor_ui_run(void) {
    fputs("atlas-monitor: built without GTK3; use the text or --json sample\n",
          stderr);
    return 1;
}
