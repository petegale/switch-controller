#pragma once
#include <cstddef>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_DMA 2
inline size_t freeMemory = 100000;
inline size_t heap_caps_get_free_size(int) { return freeMemory; }
