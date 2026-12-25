#include "core/report.h"

#include "core/util.h"

#include <stdio.h>
#include <string.h>

#ifndef MON_VERSION
#define MON_VERSION "0.1.0"
#endif

static void format_uptime(double seconds, char *out, size_t outsz) {
    if (seconds < 0) seconds = 0;
    unsigned long long s = (unsigned long long)seconds;
    unsigned long long days = s / 86400;
    unsigned long long hours = (s % 86400) / 3600;
    unsigned long long mins = (s % 3600) / 60;
    unsigned long long secs = s % 60;
    if (days > 0)
        snprintf(out, outsz, "%llud %lluh %llum", days, hours, mins);
    else if (hours > 0)
        snprintf(out, outsz, "%lluh %llum", hours, mins);
    else if (mins > 0)
        snprintf(out, outsz, "%llum %llus", mins, secs);
    else
        snprintf(out, outsz, "%llus", secs);
}

void mon_report_text(const MonSample *s, FILE *out) {
    if (!out) return;
    if (!s) {
        fputs("(no data)\n", out);
        return;
    }
    char up[64];
    format_uptime(s->uptime, up, sizeof up);
    fprintf(out, "CPU      %5.1f%%", s->cpu_pct);
    if (s->ncpu > 0) fprintf(out, "  (%d cores)", s->ncpu);
    fprintf(out, "   load %.2f %.2f %.2f\n", s->load[0], s->load[1],
            s->load[2]);
    if (s->ncpu > 0) {
        fputs("Cores    ", out);
        for (int i = 0; i < s->ncpu && i < 16; i++)
            fprintf(out, "%s%.0f%%", i ? " " : "", s->per_cpu[i]);
        if (s->ncpu > 16) fprintf(out, " ... (%d more)", s->ncpu - 16);
        fputc('\n', out);
    }
    char mt[32], mu[32], st[32], su[32];
    mon_format_bytes(s->mem_total_kb * 1024ULL, mt, sizeof mt);
    mon_format_bytes(s->mem_used_kb * 1024ULL, mu, sizeof mu);
    mon_format_bytes(s->swap_total_kb * 1024ULL, st, sizeof st);
    mon_format_bytes(s->swap_used_kb * 1024ULL, su, sizeof su);
    fprintf(out, "Memory   %s / %s (%.1f%%)   Swap %s / %s (%.1f%%)\n", mu, mt,
            s->mem_pct, su, st, s->swap_pct);
    char rxr[32], txr[32], rxt[32], txt[32];
    mon_format_bytes((unsigned long long)s->net_rx_rate, rxr, sizeof rxr);
    mon_format_bytes((unsigned long long)s->net_tx_rate, txr, sizeof txr);
    mon_format_bytes(s->net_rx_bytes, rxt, sizeof rxt);
    mon_format_bytes(s->net_tx_bytes, txt, sizeof txt);
    fprintf(out, "Network  rx %s/s  tx %s/s   total %s / %s\n", rxr, txr, rxt,
            txt);
    fprintf(out, "Uptime   %s   processes %llu (%llu running)\n", up,
            s->procs, s->running);
    if (s->ntop > 0) {
        fputs("\n   PID   CPU%        RSS  S NAME\n", out);
        for (int i = 0; i < s->ntop; i++) {
            const MonProc *p = &s->top[i];
            char rss[32];
            mon_format_bytes(p->rss_kb * 1024ULL, rss, sizeof rss);
            fprintf(out, "%6ld %5.1f%% %10s  %c ", p->pid, p->cpu_pct, rss,
                    p->state ? p->state : '?');
            mon_write_utf8(out, p->name);
            fputc('\n', out);
        }
    }
}

void mon_report_json(const MonSample *s, FILE *out) {
    if (!out) return;
    if (!s) {
        fputs("{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\""
              MON_VERSION "\",\"present\":false}\n",
              out);
        return;
    }
    fputs("{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\""
          MON_VERSION "\",\"present\":true,\"cpu\":",
          out);
    fprintf(out, "%.2f,\"ncpu\":%d,\"per_cpu\":[", s->cpu_pct, s->ncpu);
    for (int i = 0; i < s->ncpu; i++) {
        if (i) fputc(',', out);
        fprintf(out, "%.2f", s->per_cpu[i]);
    }
    fprintf(out, "],\"load\":[%.2f,%.2f,%.2f],\"uptime\":%.2f,"
                 "\"procs\":%llu,\"running\":%llu,\"process_count\":%llu,"
                 "\"mem_total_kb\":%llu,\"mem_avail_kb\":%llu,"
                 "\"mem_used_kb\":%llu,\"mem_pct\":%.2f,"
                 "\"swap_total_kb\":%llu,\"swap_free_kb\":%llu,"
                 "\"swap_used_kb\":%llu,\"swap_pct\":%.2f,"
                 "\"net_rx_bytes\":%llu,\"net_tx_bytes\":%llu,"
                 "\"net_rx_rate\":%.2f,\"net_tx_rate\":%.2f,\"top\":[",
            s->load[0], s->load[1], s->load[2], s->uptime, s->procs,
            s->running, s->process_count, s->mem_total_kb, s->mem_avail_kb,
            s->mem_used_kb, s->mem_pct, s->swap_total_kb, s->swap_free_kb,
            s->swap_used_kb, s->swap_pct, s->net_rx_bytes, s->net_tx_bytes,
            s->net_rx_rate, s->net_tx_rate);
    for (int i = 0; i < s->ntop; i++) {
        const MonProc *p = &s->top[i];
        if (i) fputc(',', out);
        fprintf(out, "{\"pid\":%ld,\"name\":", p->pid);
        mon_json_string(out, p->name);
        fprintf(out, ",\"cpu\":%.2f,\"rss_kb\":%llu,\"state\":",
                p->cpu_pct, p->rss_kb);
        char st[2] = {p->state ? p->state : '?', '\0'};
        mon_json_string(out, st);
        fputc('}', out);
    }
    fputs("]}\n", out);
}
