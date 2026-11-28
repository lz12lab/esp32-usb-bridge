#pragma once

#include <usb/usb_host.h>

#include "esp32_handler/BulkTransferState.h"

namespace usbipdcpp {

class Esp32TransferOperator;

// Owns one USB/IP transfer. Large bulk payloads live in PSRAM independently of
// the small internal DMA buffer, which may be released before the reply is sent.
class Esp32Transfer {
public:
    usb_transfer_t* native() const { return native_; }
    std::uint8_t* data() const {
        if (staging_) return staging_;
        return native_ ? native_->data_buffer + (is_control() ? USB_SETUP_PACKET_SIZE : 0) : nullptr;
    }
    std::size_t requested() const { return progress_.requested(); }
    std::size_t completed() const { return progress_.completed(); }
    std::size_t chunk_requested() const { return progress_.chunk_requested(); }
    std::size_t chunk_submitted() const { return progress_.chunk_submitted(); }
    bool is_staged() const { return staging_ != nullptr; }
    bool is_in() const { return (endpoint_ & 0x80) != 0; }
    bool is_control() const { return (endpoint_ & 0x7f) == 0; }
    std::uint8_t endpoint() const { return endpoint_; }
    void set_endpoint(std::uint8_t endpoint) {
        endpoint_ = endpoint;
        if (native_) native_->bEndpointAddress = endpoint;
    }

private:
    friend class Esp32TransferOperator;
    Esp32Transfer(std::size_t requested, std::uint8_t endpoint)
        : progress_(requested), endpoint_(endpoint) {}

    usb_transfer_t* native_ = nullptr;
    std::size_t native_budget_bytes_ = 0;
    std::uint8_t* staging_ = nullptr;
    BulkTransferState progress_;
    std::uint8_t endpoint_;
};

} // namespace usbipdcpp
