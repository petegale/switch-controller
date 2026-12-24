#pragma once
#include <stdlib.h>
#define heap_caps_malloc(n, c) malloc(n)
#define heap_caps_calloc(a, n, c) calloc(a, n)
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_SPIRAM 2
inline unsigned heap_caps_get_free_size(int) { return 1; }
inline unsigned heap_caps_get_largest_free_block(int) { return 1; }
