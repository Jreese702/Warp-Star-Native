// DroidPlay change: the port's log lines on the host's stderr, which the Android front end copies to logcat and log.txt
#include "lsfg_log.h"

#include <stdarg.h>
#include <stdio.h>

void lsfg_log(const char* tag, const char* fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    fprintf(stderr, "[framegen] %s: %s\n", tag, line);
}
