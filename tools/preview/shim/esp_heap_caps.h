// LVGL's memory on the device is PSRAM; here it is ordinary memory.
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_realloc(p, n, caps) realloc(p, n)
#define heap_caps_free(p) free(p)
