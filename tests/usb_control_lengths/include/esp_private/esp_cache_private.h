#pragma once

#include <usb/usb_host.h>

inline esp_err_t esp_cache_get_alignment(std::uint32_t, std::size_t* alignment) {
    *alignment = 0;
    return ESP_OK;
}
