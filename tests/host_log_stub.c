/* Host stub for source/log.c: savefile.c only logs, so every call is a no-op.
 * (log.h also declares log_init/log_clear/log_text/log_under_mgba; they are stubbed so a
 * later source that calls them still links.) */
#include <stdarg.h>
#include "log.h"

void log_init(void) {}
int log_under_mgba(void) { return 0; }
void log_line(const char* fmt, ...) { (void)fmt; }
void log_clear(void) {}
const char* log_text(void) { return ""; }
int log_flush_to_sd(const char* path) { (void)path; return 0; }
