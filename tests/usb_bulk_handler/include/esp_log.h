#pragma once
#include <spdlog/spdlog.h>
#include <esp_heap_caps.h>
inline const char* esp_err_to_name(int) { return "host test error"; }
#define ESP_LOGE(...) ::spdlog::error(__VA_ARGS__)
