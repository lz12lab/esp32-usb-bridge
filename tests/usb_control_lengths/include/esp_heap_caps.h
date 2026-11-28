#pragma once

#include <cstddef>
#include <cstdint>

inline constexpr unsigned MALLOC_CAP_DMA = 1;
inline constexpr unsigned MALLOC_CAP_INTERNAL = 2;
inline constexpr unsigned MALLOC_CAP_SPIRAM = 4;
inline constexpr unsigned MALLOC_CAP_8BIT = 8;
inline constexpr unsigned MALLOC_CAP_CACHE_ALIGNED = 16;
void* heap_caps_malloc(std::size_t bytes, std::uint32_t caps);
void heap_caps_free(void* allocation);
inline unsigned heap_caps_get_free_size(unsigned) { return 0; }
inline unsigned heap_caps_get_largest_free_block(unsigned) { return 0; }
