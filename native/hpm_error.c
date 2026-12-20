#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "hpm_native.h"
#include <stdarg.h>
#include <stdio.h>

static char g_err[512] = "";

const char *hpm_last_error(void) { return g_err; }

void hpm_set_error(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(g_err, sizeof g_err, fmt, ap);
	va_end(ap);
}
