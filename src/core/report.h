#ifndef ATLAS_MONITOR_REPORT_H
#define ATLAS_MONITOR_REPORT_H

#include <stdio.h>

#include "core/monitor.h"

void mon_report_text(const MonSample *sample, FILE *out);
void mon_report_json(const MonSample *sample, FILE *out);

#endif
