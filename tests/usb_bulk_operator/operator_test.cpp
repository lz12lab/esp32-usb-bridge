#include "esp32_handler/Esp32TransferOperator.h"

#include <iostream>
#include <stdexcept>
#include <cstring>
#include <cstdlib>
#include <unordered_map>
#include <vector>
#include <esp_heap_caps.h>

using namespace usbipdcpp;

static std::size_t dma_bytes = 0;
static std::size_t dma_peak = 0;
static std::size_t staging_bytes = 0;
static bool fail_dma = false;
static bool fail_staging = false;
static std::unordered_map<void*, std::size_t> staging_allocations;

static void check(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}

void* heap_caps_malloc(std::size_t bytes, std::uint32_t caps) {
    check(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), "large buffers must use PSRAM");
    if (fail_staging) return nullptr;
    auto* ptr = std::malloc(bytes);
    if (ptr) {
        std::memset(ptr, 0xcd, bytes);
        staging_allocations[ptr] = bytes;
        staging_bytes += bytes;
    }
    return ptr;
}
void heap_caps_free(void* allocation) {
    staging_bytes -= staging_allocations.at(allocation);
    staging_allocations.erase(allocation);
    std::free(allocation);
}

esp_err_t usb_host_transfer_alloc(std::size_t bytes, int iso_packets, usb_transfer_t** result) {
    if (fail_dma) return ESP_ERR_NO_MEM;
    *result = new usb_transfer_t{.data_buffer = new std::uint8_t[bytes]{},
                                 .data_buffer_size = bytes, .num_isoc_packets = iso_packets};
    dma_bytes += bytes;
    dma_peak = std::max(dma_peak, dma_bytes);
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t* transfer) {
    dma_bytes -= transfer->data_buffer_size;
    delete[] transfer->data_buffer;
    delete transfer;
    return ESP_OK;
}
array_data_type<16> UsbIpIsoPacketDescriptor::to_bytes() const {
    throw std::logic_error("unexpected ISO");
}
void UsbIpIsoPacketDescriptor::from_socket(asio::ip::tcp::socket&) {
    throw std::logic_error("unexpected ISO");
}
const char* TransferErrorCategory::name() const noexcept { return "bulk-test"; }
std::string TransferErrorCategory::message(int) const { return "bulk-test error"; }

int main() {
    Esp32TransferOperator op;
    op.endpoint_mps_map_[0x81] = 64;
    op.endpoint_mps_map_[0x01] = 64;
    op.endpoint_type_map_[0x81] = static_cast<std::uint8_t>(EndpointAttributes::Bulk);
    op.endpoint_type_map_[0x01] = static_cast<std::uint8_t>(EndpointAttributes::Bulk);
    const UsbIpHeaderBasic header{.direction = UsbIpDirection::In, .ep = 1};
    auto* transfer = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(65536, 0, header, {}));
    if (!transfer) {
        std::cerr << "64 KiB bulk IN rejected instead of staged with bounded DMA\n";
        return 1;
    }
    check(transfer->is_staged() && !transfer->native() && dma_bytes == 0,
          "queued large transfers must not allocate DMA");
    check(transfer->requested() == 65536, "logical length must remain 64 KiB");
    for (int chunk = 0; chunk < 4; ++chunk) {
        check(op.prepare_bulk_chunk(*transfer, 64, 0) == ESP_OK, "IN prepare failed");
        auto* native = transfer->native();
        check(native->num_bytes == 16384, "IN chunks must be 16 KiB");
        std::memset(native->data_buffer, chunk + 1, 16384);
        native->actual_num_bytes = 16384;
        bool more = false;
        check(op.complete_bulk_chunk(*transfer, more) == ESP_OK, "IN completion failed");
        check(more == (chunk < 3), "IN logical completion occurred at wrong chunk");
    }
    check(transfer->completed() == 65536, "IN aggregate length incorrect");
    for (std::size_t i = 0; i < 65536; ++i)
        check(transfer->data()[i] == i / 16384 + 1, "IN staging data order incorrect");
    op.release_native(*transfer);
    check(dma_bytes == 0 && op.get_actual_length(transfer) == 65536 && op.transfer_is_in(transfer),
          "reply must remain readable after DMA release");
    op.free_transfer_handle(transfer);

    const UsbIpHeaderBasic out_header{.direction = UsbIpDirection::Out, .ep = 1};
    auto* out = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(65536, 0, out_header, {}));
    check(out != nullptr, "OUT allocation failed");
    for (std::size_t i = 0; i < 65536; ++i) out->data()[i] = static_cast<std::uint8_t>(i / 16384 + 9);
    for (int chunk = 0; chunk < 4; ++chunk) {
        check(op.prepare_bulk_chunk(*out, 64, USB_TRANSFER_FLAG_ZERO_PACK) == ESP_OK, "OUT prepare failed");
        auto* native = out->native();
        check(bool(native->flags & USB_TRANSFER_FLAG_ZERO_PACK) == (chunk == 3), "unexpected intermediate ZLP");
        for (int i = 0; i < native->num_bytes; ++i)
            check(native->data_buffer[i] == chunk + 9, "OUT chunk copied from wrong offset");
        native->actual_num_bytes = native->num_bytes;
        bool more = false;
        check(op.complete_bulk_chunk(*out, more) == ESP_OK && more == (chunk < 3), "OUT progress incorrect");
    }
    check(out->completed() == 65536 && !op.transfer_is_in(out), "OUT result incorrect");
    op.free_transfer_handle(out);

    auto* short_in = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(65536, 0, header, {}));
    check(op.prepare_bulk_chunk(*short_in, 64, 0) == ESP_OK, "short IN prepare failed");
    std::memset(short_in->native()->data_buffer, 7, 31);
    short_in->native()->actual_num_bytes = 31;
    bool more = true;
    check(op.complete_bulk_chunk(*short_in, more) == ESP_OK && !more && short_in->completed() == 31,
          "short IN must finish at actual length");
    check(short_in->data()[30] == 7 && short_in->data()[31] == 0xcd, "short IN copied unused DMA bytes");
    op.free_transfer_handle(short_in);

    auto* padded = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(16385, 0, header, {}));
    check(op.prepare_bulk_chunk(*padded, 64, 0) == ESP_OK, "padded IN first prepare failed");
    padded->native()->actual_num_bytes = 16384;
    check(op.complete_bulk_chunk(*padded, more) == ESP_OK && more, "padded IN first completion failed");
    check(op.prepare_bulk_chunk(*padded, 64, 0) == ESP_OK && padded->native()->num_bytes == 64,
          "last IN packet must round only DMA size");
    std::memset(padded->native()->data_buffer, 5, 64);
    padded->native()->actual_num_bytes = 64;
    check(op.complete_bulk_chunk(*padded, more) == ESP_OK && !more && padded->completed() == 16385,
          "last IN padding leaked into logical length");
    op.free_transfer_handle(padded);

    auto* failed = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(65536, 0, header, {}));
    check(op.prepare_bulk_chunk(*failed, 64, 0) == ESP_OK, "error test prepare failed");
    failed->native()->actual_num_bytes = 16385;
    check(op.complete_bulk_chunk(*failed, more) == ESP_ERR_INVALID_SIZE && !more && failed->completed() == 0,
          "invalid actual length must be rejected before copy");
    failed->native()->status = USB_TRANSFER_STATUS_ERROR;
    failed->native()->actual_num_bytes = 8;
    check(op.complete_bulk_chunk(*failed, more) == ESP_OK && !more && failed->completed() == 0,
          "error completion must not expose unverified data");
    check(failed->data()[0] == 0xcd, "error completion copied invalid bytes");
    op.free_transfer_handle(failed);

    // PSRAM allocation failure must release both the byte budget and request slot.
    fail_staging = true;
    check(!op.alloc_transfer_handle(65536, 0, header, {}), "PSRAM failure not propagated");
    fail_staging = false;
    auto* retry = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(65536, 0, header, {}));
    fail_dma = true;
    check(op.prepare_bulk_chunk(*retry, 64, 0) == ESP_ERR_NO_MEM, "DMA failure not propagated");
    fail_dma = false;
    check(op.prepare_bulk_chunk(*retry, 64, 0) == ESP_OK, "DMA reservation leaked after failure");
    op.free_transfer_handle(retry);

    std::vector<void*> full_staging;
    full_staging.push_back(op.alloc_transfer_handle(1024 * 1024, 0, header, {}));
    full_staging.push_back(op.alloc_transfer_handle(1024 * 1024, 0, header, {}));
    check(full_staging[0] && full_staging[1] && staging_bytes == 2 * 1024 * 1024,
          "two bounded 1 MiB requests should fit staging budget");
    check(!op.alloc_transfer_handle(65536, 0, header, {}), "global 2 MiB PSRAM budget exceeded");
    for (auto* p : full_staging) op.free_transfer_handle(p);
    check(!op.alloc_transfer_handle(1024 * 1024 + 1, 0, header, {}), "1 MiB logical cap exceeded");

    const UsbIpHeaderBasic control_header{.direction = UsbIpDirection::In, .ep = 0};
    check(!op.alloc_transfer_handle(65536, 0, control_header, {}), "large control must not use bulk chunking");
    op.endpoint_type_map_[0x81] = static_cast<std::uint8_t>(EndpointAttributes::Interrupt);
    check(!op.alloc_transfer_handle(65536, 0, header, {}), "large interrupt must not use bulk chunking");
    op.endpoint_type_map_[0x81] = static_cast<std::uint8_t>(EndpointAttributes::Bulk);
    check(!op.alloc_transfer_handle(65536, 1, header, {}), "ISO must remain unsupported");

    std::vector<void*> requests;
    for (int i = 0; i < 16; ++i) requests.push_back(op.alloc_transfer_handle(0, 0, out_header, {}));
    for (auto* p : requests) check(p != nullptr, "bounded zero-length request failed early");
    check(!op.alloc_transfer_handle(0, 0, out_header, {}), "global 16 request limit exceeded");
    for (auto* p : requests) op.free_transfer_handle(p);
    std::vector<Esp32Transfer*> dma_limited;
    for (int i = 0; i < 4; ++i) {
        auto* p = static_cast<Esp32Transfer*>(op.alloc_transfer_handle(65536, 0, header, {}));
        check(p != nullptr, "DMA budget test staging allocation failed");
        dma_limited.push_back(p);
        check(op.prepare_bulk_chunk(*p, 64, 0) == (i < 3 ? ESP_OK : ESP_ERR_NO_MEM),
              "global DMA budget admitted too many physical transfers");
    }
    for (auto* p : dma_limited) op.free_transfer_handle(p);
    check(dma_bytes == 0 && staging_bytes == 0 && staging_allocations.empty(), "transfer resources leaked");
    check(dma_peak <= 48 * 1024, "DMA allocations exceeded global budget");
    std::cout << "bulk operator: 64 KiB IN/OUT, ordering, short/final packets, failures and memory limits passed\n";
}
