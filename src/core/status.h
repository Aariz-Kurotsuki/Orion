#ifndef ATLAS_MONITOR_STATUS_H
#define ATLAS_MONITOR_STATUS_H

#include "core/monitor.h"

/* Contract-v1 status publishing under <cache>/atlas-monitor/status.json. */

char *mon_status_path(void);
int mon_status_write(const MonSample *sample, const char *state);
void mon_status_remove(void);
int mon_status_print_json(void);

#endif
