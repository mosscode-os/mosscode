/*
 * The few Arduino things the MeshCore core uses, so it builds on ESP-IDF and
 * the host without the Arduino core: Stream/Print, Serial (log output), ltoa.
 */
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Stream.h"

#ifdef __cplusplus
extern "C" {
#endif
char *ltoa(long value, char *buf, int base);
#ifdef __cplusplus
}

extern Stream Serial;
#endif
