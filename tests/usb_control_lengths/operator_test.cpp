#include "esp32_handler/Esp32TransferOperator.h"
#include "esp32_handler/ControlTransferLengths.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace usbipdcpp;

void* heap_caps_malloc(std::size_t bytes, std::uint32_t) { return std::malloc(bytes); }
void heap_caps_free(void* allocation) { std::free(allocation); }

// Replace only the ESP hardware allocator; exercise the real operator and its
// real transfer budget. The exact requested size is deliberately not rounded.
esp_err_t usb_host_transfer_alloc(std::size_t bytes, int iso_packets, usb_transfer_t** result) {
    auto* data = new std::uint8_t[bytes]{};
    *result = new usb_transfer_t{.data_buffer = data, .data_buffer_size = bytes,
                                 .num_isoc_packets = iso_packets};
    return ESP_OK;
}

esp_err_t usb_host_transfer_free(usb_transfer_t* transfer) {
    delete[] transfer->data_buffer;
    delete transfer;
    return ESP_OK;
}

// Satisfy the real operator's unused ISO virtual-method references without
// bringing in the server/session implementation. Unexpected use fails loudly.
array_data_type<16> UsbIpIsoPacketDescriptor::to_bytes() const {
    throw std::logic_error("ISO is outside the control test");
}
void UsbIpIsoPacketDescriptor::from_socket(asio::ip::tcp::socket&) {
    throw std::logic_error("ISO is outside the control test");
}
const char* TransferErrorCategory::name() const noexcept { return "control-test"; }
std::string TransferErrorCategory::message(int) const { return "control-test error"; }

static void expect_equal(std::size_t actual, std::size_t expected, const char* label) {
    if (actual != expected) {
        std::cerr << label << ": expected " << expected << ", got " << actual << '\n';
        std::exit(1);
    }
}

int main() {
    Esp32TransferOperator op;
    op.endpoint_mps_map_[0x80] = 64;
    op.endpoint_mps_map_[0x00] = 64;

    const UsbIpHeaderBasic header{.direction = UsbIpDirection::In, .ep = 0};
    const SetupPacket get_max_lun{.request_type = 0xa1, .request = 0xfe, .length = 1};
    auto* transfer = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(1, 0, header, get_max_lun));
    if (!transfer) {
        std::cerr << "GET_MAX_LUN allocation unexpectedly failed\n";
        return 1;
    }
    const auto allocated = transfer->native()->data_buffer_size;
    op.free_transfer_handle(transfer);
    if (allocated != 72) {
        std::cerr << "GET_MAX_LUN DMA buffer: expected 72 bytes (8 setup + 64 data), got "
                  << allocated << '\n';
        return 1;
    }

    struct Fixture {
        std::uint16_t length;
        std::uint16_t mps;
        bool is_in;
        std::size_t expected_data_bytes;
        std::size_t expected_allocation;
    };
    // Hand-derived from EP0's data-stage MPS; setup remains eight bytes.
    const Fixture fixtures[] = {
        {0, 64, true, 0, 8}, {1, 64, true, 64, 72},
        {9, 64, true, 64, 72}, {18, 64, true, 64, 72},
        {64, 64, true, 64, 72}, {65, 64, true, 128, 136},
        {18, 8, true, 24, 32}, {18, 16, true, 32, 40},
        {18, 32, true, 32, 40}, {1, 0, true, 1, 9},
        {0, 64, false, 0, 8}, {1, 64, false, 1, 9},
        {65, 64, false, 65, 73},
        {16383, 64, true, 16384, 16392},
        {16384, 64, true, 16384, 16392},
        {16383, 64, false, 16383, 16391},
    };
    for (const auto& test : fixtures) {
        op.endpoint_mps_map_[0x80] = test.mps;
        op.endpoint_mps_map_[0x00] = test.mps;
        const UsbIpHeaderBasic request_header{
            .direction = test.is_in ? UsbIpDirection::In : UsbIpDirection::Out, .ep = 0};
        const SetupPacket setup{.request_type = static_cast<std::uint8_t>(test.is_in ? 0x80 : 0),
                                .request = 6, .length = test.length};
        auto* handle = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(test.length, 0, request_header, setup));
        if (!handle) {
            std::cerr << "valid control allocation unexpectedly failed\n";
            return 1;
        }
        auto* trx = handle->native();
        expect_equal(trx->data_buffer_size, test.expected_allocation, "control DMA allocation");
        expect_equal(esp32_control_data_bytes(test.length, test.is_in, test.mps),
                     test.expected_data_bytes, "control submitted data length");
        expect_equal(setup.length, test.length, "USB setup wLength remains unchanged");
        // IDF reports setup + actual data. Padding capacity must not be reported
        // as transferred data or forwarded to the USB/IP client.
        trx->actual_num_bytes = USB_SETUP_PACKET_SIZE + test.length;
        expect_equal(op.get_actual_length(handle), test.length, "control completion data length");
        op.free_transfer_handle(handle);
    }

    op.endpoint_mps_map_[0x80] = 64;
    const SetupPacket large_setup{.request_type = 0x80, .length = 16384};
    auto* first = op.alloc_transfer_handle(16384, 0, header, large_setup);
    auto* second = op.alloc_transfer_handle(16384, 0, header, large_setup);
    auto* third = op.alloc_transfer_handle(16384, 0, header, large_setup);
    if (!first || !second || third) {
        std::cerr << "48 KiB DMA budget must include setup/alignment bytes\n";
        return 1;
    }
    op.free_transfer_handle(first);
    op.free_transfer_handle(second);
    if (op.alloc_transfer_handle(16385, 0, header, large_setup)) {
        std::cerr << "16 KiB client transfer cap must remain enforced\n";
        return 1;
    }

    // The setup direction determines control data-stage alignment, even if a
    // malformed header disagrees. Allocation must cover the real USB request.
    const UsbIpHeaderBasic out_header{.direction = UsbIpDirection::Out, .ep = 0};
    auto* direction_mismatch = static_cast<Esp32Transfer*>(
        op.alloc_transfer_handle(1, 0, out_header, get_max_lun));
    expect_equal(direction_mismatch->native()->data_buffer_size, 72, "setup IN allocation");
    op.free_transfer_handle(direction_mismatch);

    std::cout << "control lengths: DMA allocation, submitted data stage, OUT/zero/MPS boundaries, "
                 "completion length and budgets passed\n";
}

