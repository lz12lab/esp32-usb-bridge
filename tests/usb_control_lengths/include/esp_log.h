#pragma once

#include <esp_heap_caps.h>

// Logging has no bearing on DMA length selection. Keep its arguments checked.
template<class... Args> void control_test_log(Args&&...) {}
#define SPDLOG_INFO(...) control_test_log(__VA_ARGS__)
#define SPDLOG_DEBUG(...) control_test_log(__VA_ARGS__)
#define SPDLOG_ERROR(...) control_test_log(__VA_ARGS__)

inline unsigned esp_get_free_heap_size() { return 0; }
inline unsigned esp_get_minimum_free_heap_size() { return 0; }
inline const char* esp_err_to_name(int) { return "test allocation error"; }

