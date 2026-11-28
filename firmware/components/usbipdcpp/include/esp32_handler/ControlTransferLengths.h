#pragma once

#include <cstddef>

namespace usbipdcpp {

// ESP-IDF's control IN DMA descriptor covers whole MPS packets. Only round the
// data stage: callers add the eight-byte setup packet separately and preserve
// setup.wLength. Lengths are already bounded by the backend's 16 KiB limit.
constexpr std::size_t esp32_control_data_bytes(std::size_t length, bool is_in,
                                               std::size_t mps) noexcept {
    if (!is_in || mps == 0 || length % mps == 0) {
        return length;
    }
    return length + mps - length % mps;
}

} // namespace usbipdcpp
