#ifndef ATLAS_MONITOR_UTIL_H
#define ATLAS_MONITOR_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* Small shared helpers: formatting, UTF-8 safety, bounded reads and atomic
 * writes for state files. */

void mon_format_bytes(unsigned long long bytes, char *out, size_t outsz);
void mon_format_number(unsigned long long n, char *out, size_t outsz);

bool mon_utf8_valid(const char *s, size_t len);
/* Writes a valid UTF-8 rendering of s to f (invalid bytes become '?'). */
void mon_write_utf8(FILE *f, const char *s);
/* Writes a JSON string literal; invalid UTF-8 bytes become \ufffd. */
void mon_json_string(FILE *f, const char *s);

/* Reads a regular file up to max bytes, rejecting NUL bytes. */
int mon_read_small_file(const char *path, size_t max, char **out,
                         size_t *out_len, char *err, size_t errsz);
int mon_mkdir_p(const char *path, int mode);
int mon_write_atomic(const char *path, const char *data, size_t len,
                      char *err, size_t errsz);
/* Same atomic temp+rename write without fsync, for cache-style status files
 * refreshed frequently where durability across a crash is not required. */
int mon_write_atomic_nosync(const char *path, const char *data, size_t len,
                            char *err, size_t errsz);

#endif
