/* For GEMU's tests of the device core, built 16-bit for DOS: CHECK, and the
 * parts of GEMU16 the core calls.  The host's clock is a counter that waiting
 * moves on. */
#pragma once
#include "gemu/console.h"
#include "gemu/util.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned long checks;
#define CHECK(expr) do { checks++; if (!(expr)) { \
    printf("FAILED: %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

void gemu_err(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); }
void gemu_log(const char *fmt, ...) { (void)fmt; }
void gemu_exit(int code) { exit(code); }
static uint32_t host_ms = 4294967000UL;      /* it wraps during the tests */
uint32_t gemu_host_ms(void) { return host_ms; }
void     gemu_sleep_ms(unsigned ms) { host_ms += ms; }

/* the emulator's model, or this tests nothing */
typedef char far_16_bit_build[sizeof(int) == 2 && sizeof(void *) == 4 ? 1 : -1];
