// DroidPlay change: the port's log lines go to the host's stderr (logcat tag DroidPlay and log.txt), not to logcat alone
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void lsfg_log(const char* tag, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

#ifdef __cplusplus
}
#endif
