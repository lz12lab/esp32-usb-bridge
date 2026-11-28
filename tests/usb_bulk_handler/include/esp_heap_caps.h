#pragma once
#include <cstddef>
inline constexpr unsigned MALLOC_CAP_DMA = 1;
inline constexpr unsigned MALLOC_CAP_INTERNAL = 2;
inline constexpr unsigned MALLOC_CAP_SPIRAM = 4;
inline constexpr unsigned MALLOC_CAP_8BIT = 8;
inline constexpr unsigned MALLOC_CAP_CACHE_ALIGNED = 16;
void* heap_caps_malloc(std::size_t, unsigned);
void heap_caps_free(void*);
inline unsigned esp_get_free_heap_size() { return 0; }
inline unsigned esp_get_minimum_free_heap_size() { return 0; }
inline unsigned heap_caps_get_free_size(unsigned) { return 0; }
inline unsigned heap_caps_get_largest_free_block(unsigned) { return 0; }
