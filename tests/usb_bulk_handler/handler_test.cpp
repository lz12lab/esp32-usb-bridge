#include "esp32_handler/Esp32DeviceHandler.h"
#include "usbipdcpp/virtual_device/TransferResponder.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <unistd.h>

using namespace usbipdcpp;
using namespace std::chrono_literals;

static void require(bool condition, const char* reason) {
    if (!condition) {
        std::cerr << "FAIL: " << reason << '\n';
        std::_Exit(1);
    }
}
static std::uint8_t pattern(std::size_t offset) {
    return static_cast<std::uint8_t>(offset * 17 + (offset >> 8) * 31 + 7);
}

// The only substituted layer is ESP-IDF's host hardware. In-flight URBs are
// never completed inline by submit/flush, matching IDF's event-thread contract.
namespace hw {
struct Submission {
    std::uint32_t seq;
    std::uint8_t endpoint;
    int length;
    std::uint32_t flags;
    std::vector<std::uint8_t> out;
};
std::mutex mutex;
std::condition_variable changed;
std::vector<usb_transfer_t*> active;
std::vector<usb_transfer_t*> deferred;
std::vector<Submission> history;
std::set<usb_transfer_t*> allocations;
std::set<void*> staging;
std::size_t dma_bytes = 0, peak_dma = 0;
unsigned halt_count = 0, flush_count = 0, clear_count = 0;
bool fail_submit = false;

void reset() {
    std::lock_guard lock(mutex);
    require(active.empty() && deferred.empty(), "previous fixture left a USB callback pending");
    require(allocations.empty() && staging.empty(), "previous fixture leaked transfer memory");
    history.clear();
    dma_bytes = peak_dma = 0;
    halt_count = flush_count = clear_count = 0;
    fail_submit = false;
}
usb_transfer_t* head(std::uint8_t endpoint) {
    std::lock_guard lock(mutex);
    auto it = std::find_if(active.begin(), active.end(), [endpoint](auto* t) {
        return t->bEndpointAddress == endpoint;
    });
    require(it != active.end(), "expected an in-flight USB URB");
    return *it;
}
std::size_t active_count() {
    std::lock_guard lock(mutex);
    return active.size();
}
void complete(std::uint8_t endpoint, int actual, std::size_t pattern_offset = 0,
              usb_transfer_status_t status = USB_TRANSFER_STATUS_COMPLETED) {
    usb_transfer_t* transfer = nullptr;
    {
        std::lock_guard lock(mutex);
        auto it = std::find_if(active.begin(), active.end(), [endpoint](auto* t) {
            return t->bEndpointAddress == endpoint;
        });
        require(it != active.end(), "completion without a submitted URB");
        transfer = *it;
        active.erase(it); // IDF removes the URB before invoking its callback.
    }
    require(actual >= 0 && static_cast<std::size_t>(actual) <= transfer->data_buffer_size,
            "test completion exceeds native DMA allocation");
    if (endpoint & 0x80)
        for (int i = 0; i < actual; ++i) transfer->data_buffer[i] = pattern(pattern_offset + i);
    transfer->actual_num_bytes = actual;
    transfer->status = status;
    transfer->callback(transfer); // May free or resubmit transfer. Do not touch it again.
}
void deliver_flush_callbacks(usb_transfer_status_t status = USB_TRANSFER_STATUS_CANCELED,
                             int actual = 0, std::size_t offset = 0) {
    std::vector<usb_transfer_t*> callbacks;
    {
        std::lock_guard lock(mutex);
        callbacks.swap(deferred);
    }
    for (auto* transfer : callbacks) {
        require(actual >= 0 && static_cast<std::size_t>(actual) <= transfer->data_buffer_size,
                "deferred callback exceeds DMA allocation");
        if (transfer->bEndpointAddress & 0x80)
            for (int i = 0; i < actual; ++i) transfer->data_buffer[i] = pattern(offset + i);
        transfer->status = status;
        transfer->actual_num_bytes = actual;
        transfer->callback(transfer);
    }
}
}

esp_err_t usb_host_transfer_alloc(std::size_t bytes, int iso_packets, usb_transfer_t** result) {
    require(iso_packets == 0, "bulk integration tests must not request ISO packets");
    auto* data = new std::uint8_t[bytes]{};
    auto* transfer = new usb_transfer_t{.data_buffer = data, .data_buffer_size = bytes,
                                      .num_isoc_packets = iso_packets};
    {
        std::lock_guard lock(hw::mutex);
        hw::allocations.insert(transfer);
        hw::dma_bytes += bytes;
        hw::peak_dma = std::max(hw::peak_dma, hw::dma_bytes);
    }
    *result = transfer;
    return ESP_OK;
}
esp_err_t usb_host_transfer_free(usb_transfer_t* transfer) {
    {
        std::lock_guard lock(hw::mutex);
        require(std::find(hw::active.begin(), hw::active.end(), transfer) == hw::active.end(),
                "native URB freed while still in flight");
        require(std::find(hw::deferred.begin(), hw::deferred.end(), transfer) == hw::deferred.end(),
                "native URB freed before its deferred cancellation callback");
        require(hw::allocations.erase(transfer) == 1, "native transfer double free");
        hw::dma_bytes -= transfer->data_buffer_size;
    }
    delete[] transfer->data_buffer;
    delete transfer;
    return ESP_OK;
}
void* heap_caps_malloc(std::size_t bytes, unsigned caps) {
    require((caps & 4) != 0 && (caps & 8) != 0, "staging must use byte-accessible PSRAM");
    void* p = std::malloc(bytes);
    require(p != nullptr, "test allocation failed");
    std::fill_n(static_cast<std::uint8_t*>(p), bytes, 0xcd);
    std::lock_guard lock(hw::mutex);
    hw::staging.insert(p);
    return p;
}
void heap_caps_free(void* p) {
    if (!p) return;
    {
        std::lock_guard lock(hw::mutex);
        require(hw::staging.erase(p) == 1, "PSRAM staging double free");
    }
    std::free(p);
}
esp_err_t usb_host_transfer_submit(usb_transfer_t* transfer) {
    std::lock_guard lock(hw::mutex);
    if (hw::fail_submit) {
        hw::fail_submit = false;
        return ESP_ERR_INVALID_ARG;
    }
    require(hw::allocations.contains(transfer), "submit used freed/unallocated DMA buffer");
    require(std::find(hw::active.begin(), hw::active.end(), transfer) == hw::active.end(),
            "same native URB submitted twice while active");
    auto* cb = static_cast<esp32_callback_args*>(transfer->context);
    hw::Submission record{cb->seqnum, transfer->bEndpointAddress, transfer->num_bytes,
                          transfer->flags, {}};
    if (!(transfer->bEndpointAddress & 0x80))
        record.out.assign(transfer->data_buffer, transfer->data_buffer + transfer->num_bytes);
    hw::history.push_back(std::move(record));
    hw::active.push_back(transfer);
    hw::changed.notify_all();
    return ESP_OK;
}
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t, usb_transfer_t* transfer) {
    return usb_host_transfer_submit(transfer);
}
esp_err_t usb_host_endpoint_halt(usb_device_handle_t, std::uint8_t) {
    std::lock_guard lock(hw::mutex);
    ++hw::halt_count;
    return ESP_OK;
}
esp_err_t usb_host_endpoint_flush(usb_device_handle_t, std::uint8_t endpoint) {
    std::lock_guard lock(hw::mutex);
    ++hw::flush_count;
    for (auto it = hw::active.begin(); it != hw::active.end();) {
        if ((*it)->bEndpointAddress == endpoint) {
            hw::deferred.push_back(*it);
            it = hw::active.erase(it);
        } else ++it;
    }
    hw::changed.notify_all();
    return ESP_OK;
}
esp_err_t usb_host_endpoint_clear(usb_device_handle_t, std::uint8_t) {
    std::lock_guard lock(hw::mutex);
    ++hw::clear_count;
    hw::changed.notify_all();
    return ESP_OK;
}
esp_err_t usb_host_device_info(usb_device_handle_t, usb_device_info_t* info) {
    *info = {};
    return ESP_OK;
}
esp_err_t usb_host_interface_claim(usb_host_client_handle_t, usb_device_handle_t, int, int) { return ESP_OK; }
esp_err_t usb_host_interface_release(usb_host_client_handle_t, usb_device_handle_t, int) { return ESP_OK; }
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t, const usb_config_desc_t** result) {
    static const usb_config_desc_t config{.wTotalLength = 0, .bNumInterfaces = 0};
    *result = &config;
    return ESP_OK;
}
const usb_intf_desc_t* usb_parse_interface_descriptor(const usb_config_desc_t*, int, int, int*) { return nullptr; }
const usb_ep_desc_t* usb_parse_endpoint_descriptor_by_index(const usb_intf_desc_t*, int, int, int*) { return nullptr; }

class RecordingResponder final : public TransferResponder {
public:
    std::vector<UsbIpResponse::UsbIpRetSubmit> submits;
    std::vector<UsbIpResponse::UsbIpRetUnlink> unlinks;
    std::atomic<unsigned> wakeups{0}, stops{0};
    void submit_ret_submit(UsbIpResponse::UsbIpRetSubmit&& r) override { submits.push_back(std::move(r)); }
    void enqueue_ret_submit(UsbIpResponse::UsbIpRetSubmit&& r) override { submit_ret_submit(std::move(r)); }
    void submit_ret_unlink(UsbIpResponse::UsbIpRetUnlink&& r) override { unlinks.push_back(std::move(r)); }
    void enqueue_ret_unlink(UsbIpResponse::UsbIpRetUnlink&& r) override { submit_ret_unlink(std::move(r)); }
    void wakeup_sender() override { ++wakeups; }
    void stop_transfer() override { ++stops; }
};
class InspectableHandler final : public Esp32DeviceHandler {
public:
    using Esp32DeviceHandler::Esp32DeviceHandler;
    std::size_t pending() const { return pending_count_.load(); }
    std::size_t tracked() { std::lock_guard lock(transfers_mutex_); return transfers_.size(); }
};

struct Fixture {
    UsbEndpoint in{.address = 0x81, .attributes = 2, .max_packet_size = 64};
    UsbEndpoint out{.address = 0x01, .attributes = 2, .max_packet_size = 64};
    UsbDevice device{};
    InspectableHandler handler;
    RecordingResponder responder;
    bool disconnected = false;

    explicit Fixture(std::uint16_t ep0_mps = 64)
        : handler(device, reinterpret_cast<void*>(1), reinterpret_cast<void*>(2)) {
        hw::reset();
        device.ep0_in = UsbEndpoint::get_ep0_in(ep0_mps);
        device.ep0_out = UsbEndpoint::get_ep0_out(ep0_mps);
        UsbInterface intf{};
        intf.endpoints = {{in, out}};
        device.interfaces.push_back(intf);
        error_code ec;
        handler.on_new_connection(responder, ec);
        require(!ec, "new connection failed");
    }
    ~Fixture() {
        require(handler.pending() == 0 && handler.tracked() == 0, "logical transfer retained after completion");
        if (!disconnected) {
            error_code ec;
            handler.on_disconnection(ec);
            require(!ec, "disconnect after completed transfers failed");
        }
        responder.submits.clear();
        std::lock_guard lock(hw::mutex);
        require(hw::allocations.empty() && hw::staging.empty(), "response/handler leaked DMA or PSRAM");
        require(hw::active.empty() && hw::deferred.empty(), "callback leaked after disconnect");
    }
    void submit(std::uint32_t seq, std::size_t bytes, bool is_in = true, std::uint32_t flags = 0) {
        UsbIpCommand::UsbIpCmdSubmit cmd{};
        cmd.header.seqnum = seq;
        cmd.header.ep = 1;
        cmd.header.direction = is_in ? UsbIpDirection::In : UsbIpDirection::Out;
        cmd.transfer_buffer_length = bytes;
        cmd.transfer_flags = flags;
        auto* op = handler.get_transfer_operator();
        auto* transfer = static_cast<Esp32Transfer*>(op->alloc_transfer_handle(bytes, 0, cmd.header, cmd.setup));
        require(transfer != nullptr, "valid logical bulk request allocation rejected");
        cmd.transfer = TransferHandle(transfer, op);
        if (!is_in)
            for (std::size_t i = 0; i < bytes; ++i) transfer->data()[i] = pattern(i);
        error_code ec;
        handler.receive_urb(std::move(cmd), is_in ? in : out, device.interfaces[0], ec);
        require(!ec, "receive_urb returned unexpected error");
    }
    void submit_control_in(std::uint32_t seq, std::uint16_t bytes) {
        submit_control_in(seq, SetupPacket{
                .request_type = 0x80, .request = 6, .value = 0x0100, .length = bytes});
    }
    void submit_control_in(std::uint32_t seq, SetupPacket setup) {
        UsbIpCommand::UsbIpCmdSubmit cmd{};
        cmd.header.seqnum = seq;
        cmd.header.direction = UsbIpDirection::In;
        cmd.transfer_buffer_length = setup.length;
        cmd.setup = setup;
        auto* op = handler.get_transfer_operator();
        auto* transfer = op->alloc_transfer_handle(setup.length, 0, cmd.header, cmd.setup);
        require(transfer != nullptr, "control IN allocation rejected");
        cmd.transfer = TransferHandle(transfer, op);
        error_code ec;
        handler.receive_urb(std::move(cmd), device.ep0_in, std::nullopt, ec);
        require(!ec, "control IN receive_urb returned unexpected error");
    }
    void assert_reply(std::size_t index, std::uint32_t seq, std::uint32_t actual, int status = 0) {
        require(responder.submits.size() > index, "expected exactly one logical RET_SUBMIT");
        const auto& reply = responder.submits[index];
        if (reply.header.seqnum != seq || reply.actual_length != actual ||
            reply.status != static_cast<std::uint32_t>(status)) {
            std::cerr << "reply: seq=" << reply.header.seqnum << " length=" << reply.actual_length
                      << " status=" << static_cast<std::int32_t>(reply.status)
                      << "; expected seq=" << seq << " length=" << actual << " status=" << status << '\n';
        }
        require(reply.header.seqnum == seq, "response sequence mismatch");
        require(reply.actual_length == actual, "response logical length mismatch");
        require(reply.status == static_cast<std::uint32_t>(status), "response status mismatch");
    }
    void assert_in_data(std::size_t index) {
        const auto& reply = responder.submits[index];
        auto* transfer = static_cast<Esp32Transfer*>(reply.transfer.get());
        require(transfer != nullptr, "IN response lost payload ownership");
        for (std::size_t i = 0; i < reply.actual_length; ++i)
            require(transfer->data()[i] == pattern(i), "IN chunks copied out of order or corrupted");
    }
};

static void in_64k_and_same_endpoint_fifo() {
    Fixture f;
    f.submit(1, 65536);
    f.submit(2, 13); // The storage status URB must not enter between data chunks.
    require(hw::history.size() == 1 && hw::active_count() == 1, "same endpoint URBs interleaved");
    require(f.handler.pending() == 2, "logical pending count must include queued CSW");
    for (int chunk = 0; chunk < 4; ++chunk) {
        require(hw::head(0x81)->num_bytes == 16384, "large IN must use bounded 16 KiB native chunks");
        hw::complete(0x81, 16384, chunk * 16384);
        if (chunk < 3) require(f.responder.submits.empty(), "intermediate chunk emitted a logical response");
    }
    f.assert_reply(0, 1, 65536);
    f.assert_in_data(0);
    require(hw::history.size() == 5, "expected four data chunks followed by CSW");
    for (int i = 0; i < 4; ++i) require(hw::history[i].seq == 1, "CSW overtook a data chunk");
    require(hw::history[4].seq == 2, "queued CSW did not start after final data completion");
    hw::complete(0x81, 13);
    f.assert_reply(1, 2, 13);
    require(f.responder.submits.size() == 2, "multiple replies emitted for one logical request");
    require(hw::peak_dma <= 16384 + 64, "large URB allocated whole payload in DMA memory");
}

static void out_64k_order_and_one_response() {
    for (bool zlp : {false, true}) {
        Fixture f;
        f.submit(10, 65536, false, zlp ? static_cast<std::uint32_t>(TransferFlag::URB_ZERO_PACKET) : 0);
        for (int chunk = 0; chunk < 4; ++chunk) {
            const auto& sent = hw::history.at(chunk);
            require(sent.length == 16384, "OUT chunk must be bounded to 16 KiB");
            require(((sent.flags & USB_TRANSFER_FLAG_ZERO_PACK) != 0) == (zlp && chunk == 3),
                    "USB/IP ZERO_PACKET must apply only to final chunk when explicitly requested");
            for (int i = 0; i < sent.length; ++i)
                require(sent.out[i] == pattern(chunk * 16384 + i), "OUT chunks forwarded out of order or corrupted");
            hw::complete(0x01, 16384);
            if (chunk < 3) require(f.responder.submits.empty(), "OUT intermediate completion produced reply");
        }
        f.assert_reply(0, 10, 65536);
        require(f.responder.submits.size() == 1, "OUT must produce one aggregate completion");
        require(!f.responder.submits[0].transfer, "OUT response must not expose data payload");
        require(hw::allocations.empty() && hw::staging.empty(), "OUT data was retained after completion");
    }
}

static void short_packet_and_partial_error() {
    for (auto status : {USB_TRANSFER_STATUS_COMPLETED, USB_TRANSFER_STATUS_ERROR}) {
        Fixture f;
        f.submit(20, 65536);
        f.submit(21, 13);
        hw::complete(0x81, 16384, 0);
        hw::complete(0x81, 37, 16384, status);
        // A failed native completion does not promise valid current DMA bytes;
        // only earlier successfully completed chunks belong to the response.
        f.assert_reply(0, 20, status == USB_TRANSFER_STATUS_COMPLETED ? 16421 : 16384,
                       status == USB_TRANSFER_STATUS_COMPLETED ? 0 :
                       static_cast<int>(UrbStatusType::StatusEPIPE));
        f.assert_in_data(0);
        if (status == USB_TRANSFER_STATUS_ERROR) {
            const auto* transfer = static_cast<Esp32Transfer*>(f.responder.submits[0].transfer.get());
            for (std::size_t i = 16384; i < 16421; ++i)
                require(transfer->data()[i] == 0xcd, "failed chunk copied untrusted DMA data to staging");
        }
        require(hw::history.size() == 3 && hw::history.back().seq == 21,
                "short/error completion resubmitted rest or failed to advance FIFO");
        hw::complete(0x81, 13);
        f.assert_reply(1, 21, 13);
    }
}

static void short_not_ok_reports_error_without_more_chunks() {
    Fixture f;
    f.submit(25, 65536, true, static_cast<std::uint32_t>(TransferFlag::URB_SHORT_NOT_OK));
    hw::complete(0x81, 16384);
    hw::complete(0x81, 37, 16384);
    f.assert_reply(0, 25, 16421, static_cast<int>(UrbStatusType::StatusEPIPE));
    f.assert_in_data(0);
    require(hw::history.size() == 2 && hw::active_count() == 0, "SHORT_NOT_OK did not terminate logical URB");
}

static void queued_unlink_preserves_active_transfer() {
    Fixture f;
    f.submit(30, 65536);
    f.submit(31, 65536);
    auto* active = hw::head(0x81);
    f.handler.handle_unlink_seqnum(31, 131);
    require(hw::flush_count == 0 && hw::halt_count == 0, "queued unlink canceled unrelated active URB");
    require(hw::head(0x81) == active && f.handler.pending() == 1, "queued unlink changed active transfer");
    require(f.responder.unlinks.size() == 1 && f.responder.unlinks[0].header.seqnum == 131,
            "queued unlink did not acknowledge cancellation");
    require(f.responder.unlinks[0].status == static_cast<std::uint32_t>(UrbStatusType::StatusECONNRESET),
            "queued unlink status must indicate cancellation");
    for (int i = 0; i < 4; ++i) hw::complete(0x81, 16384, i * 16384);
    f.assert_reply(0, 30, 65536);
    require(f.responder.submits.size() == 1, "unlinked queued URB must not also emit RET_SUBMIT");
}

static void active_unlink_waits_for_deferred_completion() {
    // IDF may have finished the current native chunk before unlink but not yet
    // dispatched its callback. That does not complete the remaining logical URB.
    for (bool already_completed : {false, true}) {
        Fixture f;
        f.submit(40, 65536);
        f.submit(41, 13);
        hw::complete(0x81, 16384);
        f.handler.handle_unlink_seqnum(40, 140);
        require(hw::flush_count == 1 && hw::clear_count == 1, "active unlink must halt/flush/clear endpoint");
        require(f.responder.unlinks.empty(), "active unlink freed/acknowledged URB before USB callback");
        require(hw::active_count() == 0 && hw::history.size() == 2,
                "next queued request started before canceled callback retired active request");
        hw::deliver_flush_callbacks(already_completed ? USB_TRANSFER_STATUS_COMPLETED : USB_TRANSFER_STATUS_CANCELED,
                                    already_completed ? 16384 : 0, 16384);
        require(f.responder.unlinks.size() == 1 && f.responder.unlinks[0].header.seqnum == 140,
                "active cancellation did not emit RET_UNLINK");
        require(f.responder.unlinks[0].status == static_cast<std::uint32_t>(UrbStatusType::StatusECONNRESET),
                "native completion after unlink incorrectly reported entire logical URB successful");
        require(hw::history.size() == 3 && hw::history.back().seq == 41, "active unlink did not advance FIFO");
        hw::complete(0x81, 13);
        f.assert_reply(0, 41, 13);
        require(f.responder.submits.size() == 1, "canceled active request also emitted RET_SUBMIT");
    }
}

static void disconnect_discards_queued_and_waits_for_active() {
    Fixture f;
    f.submit(50, 65536);
    f.submit(51, 65536);
    f.submit(52, 13);
    auto disconnected = std::async(std::launch::async, [&] {
        error_code ec;
        f.handler.on_disconnection(ec);
        require(!ec, "disconnect returned error");
    });
    {
        std::unique_lock lock(hw::mutex);
        require(hw::changed.wait_for(lock, 2s, [] { return hw::clear_count >= 2; }),
                "disconnect failed to cancel interface endpoints");
    }
    require(disconnected.wait_for(0ms) == std::future_status::timeout,
            "disconnect returned before active callback (would allow handler UAF)");
    require(hw::history.size() == 1, "disconnect started queued requests");
    hw::deliver_flush_callbacks();
    require(disconnected.wait_for(2s) == std::future_status::ready, "disconnect hung on software-queued URBs");
    disconnected.get();
    f.disconnected = true;
    require(f.responder.submits.empty() && f.responder.unlinks.empty(), "disconnect emitted responses after stop");
}

static void submit_failure_reclaims_and_advances() {
    {
        Fixture f;
        hw::fail_submit = true;
        f.submit(60, 65536);
        f.assert_reply(0, 60, 0, static_cast<int>(UrbStatusType::StatusEPIPE));
        require(hw::active_count() == 0, "failed initial submit left a live URB");
    }
    {
        Fixture f;
        f.submit(61, 65536);
        f.submit(62, 13);
        hw::fail_submit = true; // The second native chunk fails to enter IDF.
        hw::complete(0x81, 16384);
        f.assert_reply(0, 61, 16384, static_cast<int>(UrbStatusType::StatusEPIPE));
        f.assert_in_data(0);
        require(hw::history.size() == 2 && hw::history.back().seq == 62,
                "failed middle chunk did not release endpoint to next queued request");
        hw::complete(0x81, 13);
        f.assert_reply(1, 62, 13);
    }
}

static void removal_retires_software_queue_before_disconnect() {
    Fixture f;
    f.submit(70, 65536);
    f.submit(71, 65536);
    f.submit(72, 13);
    f.handler.on_device_removed();
    require(f.handler.pending() == 1 && f.handler.tracked() == 1,
            "device removal retained software requests that can never receive hardware callbacks");
    // The real USB host flushes the physical transfer before delivering GONE.
    // Model its still-deferred completion explicitly, without requesting another
    // endpoint operation through the handler's now-invalid device handle.
    hw::complete(0x81, 0, 0, USB_TRANSFER_STATUS_NO_DEVICE);
    f.assert_reply(0, 70, 0, static_cast<int>(UrbStatusType::StatusESHUTDOWN));
    require(hw::history.size() == 1, "removed device submitted a queued request");
    require(hw::flush_count == 0, "removal attempted to flush invalid native device handle");
}

static void actual_ret_submit_wire_frames() {
    Fixture f;
    f.submit(81, 64);
    hw::complete(0x81, 8);
    f.submit(83, 512);
    hw::complete(0x81, 13);
    f.submit(84, 31, false);
    hw::complete(0x01, 31);
    f.submit_control_in(85, 8);
    // IDF's control actual length includes setup. Make setup bytes differ from
    // data bytes so accidentally sending offset zero cannot pass this test.
    require(hw::head(0x80)->num_bytes == 72, "control IN must reserve setup plus MPS-aligned data");
    hw::complete(0x80, USB_SETUP_PACKET_SIZE + 8);
    f.submit(87, 65536);
    for (int i = 0; i < 4; ++i) hw::complete(0x81, 16384, i * 16384);
    require(f.responder.submits.size() == 5, "wire fixture expected five logical completions");

    asio::io_context io;
    asio::ip::tcp::acceptor listener(io, {asio::ip::address_v4::loopback(), 0});
    asio::ip::tcp::socket peer(io);
    peer.connect(listener.local_endpoint());
    auto sender = listener.accept();
    auto write = std::async(std::launch::async, [&] {
        for (const auto& reply : f.responder.submits) {
            error_code ec;
            // Compile/link the actual production method and its actual ESP32
            // operator. No serializer or payload sender is substituted here.
            reply.to_socket(sender, ec);
            require(!ec, "production RET_SUBMIT serialization failed");
        }
        error_code ec;
        sender.shutdown(asio::ip::tcp::socket::shutdown_send, ec);
        require(!ec, "wire test could not finish TCP stream");
    });
    std::vector<std::uint8_t> wire;
    std::array<std::uint8_t, 257> fragment{};
    for (;;) {
        error_code ec;
        const auto n = peer.read_some(asio::buffer(fragment), ec);
        wire.insert(wire.end(), fragment.begin(), fragment.begin() + n);
        require(wire.size() <= 70000, "serializer sent unbounded/excess payload");
        if (ec == asio::error::eof) break;
        require(!ec, "wire test failed to receive TCP stream");
    }
    write.get();

    // Independently decode the 48-byte USB/IP header. In particular, never use
    // production from_socket or buffer_length as the expected response framing.
    struct Expected { std::uint32_t seq, actual; bool in; std::size_t pattern_offset; };
    const Expected frames[] = {
        {81, 8, true, 0}, {83, 13, true, 0}, {84, 31, false, 0},
        {85, 8, true, USB_SETUP_PACKET_SIZE}, {87, 65536, true, 0},
    };
    std::size_t cursor = 0;
    for (const auto& expected : frames) {
        require(wire.size() - cursor >= 48, "truncated or misaligned RET_SUBMIT header");
        auto word = [&](std::size_t offset) {
            std::uint32_t value = 0;
            for (int i = 0; i < 4; ++i) value = (value << 8) | wire[cursor + offset + i];
            return value;
        };
        require(word(0) == 3, "consecutive frame is not USBIP_RET_SUBMIT (payload padding leaked)");
        require(word(4) == expected.seq, "RET_SUBMIT sequence changed or frame boundary shifted");
        require(word(8) == 0 && word(12) == 0 && word(16) == 0, "server reserved header fields must be zero");
        require(word(20) == 0, "successful test completion emitted error status");
        require(word(24) == expected.actual, "wire actual_length includes native padding/setup");
        require(word(28) == 0 && word(32) == 0 && word(36) == 0, "unexpected frame/ISO/error-count fields");
        for (int i = 40; i < 48; ++i) require(wire[cursor + i] == 0, "RET_SUBMIT tail padding is not zero");
        cursor += 48;
        const auto payload = expected.in ? expected.actual : 0;
        require(wire.size() - cursor >= payload, "wire data shorter than header actual_length");
        for (std::size_t i = 0; i < payload; ++i)
            require(wire[cursor + i] == pattern(expected.pattern_offset + i),
                    "wire payload offset/order wrong or padded bytes sent");
        cursor += payload;
    }
    require(cursor == wire.size(), "extra OUT/padding bytes remained after final RET_SUBMIT");
    require(wire.size() == 65805, "five wire frames have unexpected total byte count");
    std::cout << "wire frames: real RET_SUBMIT + ESP operator TCP roundtrip passed IN 64->8, CSW 512->13, "
                 "OUT31 header-only, control setup offset and staged 64 KiB (65805 bytes)\n";
}

static void successful_usb_traffic_does_not_log_per_request() {
    Fixture f(16); // The U-key's EP0 packet size, independent of bulk's MPS 64.
    const auto warnings = test_logging::warning_calls.load();
    const auto infos = test_logging::info_calls.load();
    const auto debugs = test_logging::debug_calls.load();
    const auto errors = test_logging::error_calls.load();
    for (std::uint32_t i = 0; i < 1000; ++i) {
        const std::uint32_t seq = 10000 + 2 * i;
        const std::uint32_t actual = i % 2 == 0 ? 24 : 18;
        // usbip-win2 compatibility relay has cleared SHORT_NOT_OK. This is a
        // successful, short feature report, not a device or protocol failure.
        f.submit_control_in(seq, SetupPacket{
                .request_type = 0xa1, .request = 1, .value = 0x0300, .length = 68});
        require(hw::head(0x80)->num_bytes == 88, "GET_REPORT changed its aligned USB length");
        hw::complete(0x80, USB_SETUP_PACKET_SIZE + actual);
        f.assert_reply(0, seq, actual);
        f.responder.submits.clear();

        f.submit(seq + 1, 64);
        hw::complete(0x81, 13);
        f.assert_reply(0, seq + 1, 13);
        f.responder.submits.clear();
    }
    // A large logical URB also must not introduce a synchronous per-result log.
    f.submit(12000, 65536);
    for (int i = 0; i < 4; ++i) hw::complete(0x81, 16384, i * 16384);
    f.assert_reply(0, 12000, 65536);
    f.assert_in_data(0);
    f.responder.submits.clear();
    std::cout << "normal USB traffic logs: warn=" << test_logging::warning_calls - warnings
              << " info=" << test_logging::info_calls - infos
              << " debug=" << test_logging::debug_calls - debugs << '\n';
    require(test_logging::warning_calls == warnings, "normal USB traffic emitted per-request warning logs");
    require(test_logging::info_calls == infos, "normal USB traffic emitted per-request info logs");
    require(test_logging::debug_calls == debugs, "INFO build evaluated disabled debug logging");
    require(test_logging::error_calls == errors, "successful USB traffic emitted an error");

    // Real input failures remain visible; quiet traffic must not silence errors.
    f.in.max_packet_size = 0;
    f.submit(12001, 64);
    f.assert_reply(0, 12001, 0, static_cast<int>(UrbStatusType::StatusEPIPE));
    require(test_logging::error_calls > errors, "invalid endpoint stopped reporting its real failure");
}

static void native_attempt_diagnostics_follow_callback_and_retry() {
    TransportDiagnostics::consume();
    Fixture f(16);
    f.submit_control_in(13000, 68);
    require(TransportDiagnostics::snapshot().native_control.pending == 1,
            "control submit did not begin native attempt timing");
    hw::complete(0x80, USB_SETUP_PACKET_SIZE + 24);
    auto normal = TransportDiagnostics::consume().native_control;
    require(normal.count == 1 && normal.errors == 0 && normal.pending == 0 && normal.lost == 0,
            "successful short native attempt statistics incorrect");
    f.responder.submits.clear();

    f.submit_control_in(13001, 68);
    hw::complete(0x80, 0, 0, USB_TRANSFER_STATUS_CANCELED);
    auto retry = TransportDiagnostics::consume().native_control;
    require(retry.count == 1 && retry.errors == 1 && retry.pending == 1 && retry.lost == 0,
            "canceled attempt did not finish and start a distinct retry");
    hw::complete(0x80, USB_SETUP_PACKET_SIZE + 18);
    auto completed = TransportDiagnostics::consume().native_control;
    require(completed.count == 1 && completed.errors == 0 && completed.pending == 0 && completed.lost == 0,
            "retry completion leaked or counted the previous attempt twice");
    f.responder.submits.clear();

    hw::fail_submit = true;
    f.submit_control_in(13002, 68);
    auto failure = TransportDiagnostics::consume().native_control;
    require(failure.count == 1 && failure.errors == 1 && failure.pending == 0 && failure.lost == 0,
            "native submission failure must complete the attempted sample as error");
    f.responder.submits.clear();
    f.submit(13003, 64);
    hw::complete(0x81, 13);
    auto reused = TransportDiagnostics::consume().native_control;
    require(reused.count == 0 && reused.pending == 0 && reused.lost == 0,
            "callback pool reused stale native control timing for bulk");
}

static void real_socket_send_finishes_response_timing() {
    TransportDiagnostics::consume();
    asio::io_context io;
    asio::ip::tcp::acceptor listener(io, {asio::ip::address_v4::loopback(), 0});
    asio::ip::tcp::socket peer(io);
    peer.connect(listener.local_endpoint());
    auto sender = listener.accept();
    auto response = UsbIpResponse::UsbIpRetSubmit::create_ret_submit_ok_without_data(14000, 0);
    response.transport_timing.start(TransportDiagnostics::Stage::RetSubmit);
    error_code ec;
    response.to_socket(sender, ec); // Actual production wire writer.
    require(!ec, "diagnostic response write failed");
    std::array<std::uint8_t, 48> wire{};
    asio::read(peer, asio::buffer(wire), ec);
    require(!ec && wire[3] == 3, "timing metadata changed RET_SUBMIT framing");
    auto success = TransportDiagnostics::consume().ret_submit;
    require(success.count == 1 && success.errors == 0 && success.pending == 0 && success.lost == 0,
            "socket-send completion did not finish response timing");

    asio::ip::tcp::socket closed(io);
    response.transport_timing.start(TransportDiagnostics::Stage::RetSubmit);
    response.to_socket(closed, ec);
    require(!!ec, "closed socket unexpectedly sent a response");
    auto failed = TransportDiagnostics::consume().ret_submit;
    require(failed.count == 1 && failed.errors == 1 && failed.pending == 0 && failed.lost == 0,
            "socket failure did not finish response timing as error");

    auto usb_error = UsbIpResponse::UsbIpRetSubmit::create_ret_submit_epipe_without_data(14001, 0);
    usb_error.transport_timing.start(TransportDiagnostics::Stage::RetSubmit);
    ec.clear();
    usb_error.to_socket(sender, ec);
    require(!ec, "USB error response should still write successfully");
    auto status_failed = TransportDiagnostics::consume().ret_submit;
    require(status_failed.count == 1 && status_failed.errors == 1 && status_failed.pending == 0,
            "USB response error was omitted from response diagnostics");

    class ThrowingOperator final : public GenericTransferOperator {
        void send_transfer_data(void*, asio::ip::tcp::socket&, std::size_t, std::error_code&) override {
            throw std::runtime_error("intentional backend send exception");
        }
    } throwing_operator;
    UsbIpHeaderBasic header{};
    header.direction = UsbIpDirection::In;
    header.ep = 1;
    auto* raw = throwing_operator.alloc_transfer_handle(1, 0, header, {});
    auto throwing = UsbIpResponse::UsbIpRetSubmit::create_ret_submit(
            14002, 0, 1, 0, 0, TransferHandle(raw, &throwing_operator));
    throwing.transport_timing.start(TransportDiagnostics::Stage::RetSubmit);
    bool threw = false;
    try { throwing.to_socket(sender, ec); }
    catch (const std::runtime_error&) { threw = true; }
    require(threw, "diagnostics swallowed the backend's send exception");
    auto exception = TransportDiagnostics::consume().ret_submit;
    require(exception.count == 1 && exception.errors == 1 && exception.pending == 0 && exception.lost == 0,
            "throwing socket path leaked pending or lost its error sample");
}

int main(int argc, char** argv) {
    alarm(30); // A broken lifecycle must fail the test, never hang CI indefinitely.
    if (argc == 2 && std::string_view(argv[1]) == "--diagnostics-only") {
        native_attempt_diagnostics_follow_callback_and_retry();
        real_socket_send_finishes_response_timing();
        alarm(0);
        std::cout << "PASS: real native attempt/retry/failure and socket completion/error/exception diagnostics\n";
        return 0;
    }
    in_64k_and_same_endpoint_fifo();
    out_64k_order_and_one_response();
    short_packet_and_partial_error();
    short_not_ok_reports_error_without_more_chunks();
    queued_unlink_preserves_active_transfer();
    active_unlink_waits_for_deferred_completion();
    disconnect_discards_queued_and_waits_for_active();
    submit_failure_reclaims_and_advances();
    removal_retires_software_queue_before_disconnect();
    actual_ret_submit_wire_frames();
    successful_usb_traffic_does_not_log_per_request();
    native_attempt_diagnostics_follow_callback_and_retry();
    real_socket_send_finishes_response_timing();
    alarm(0);
    std::cout << "bulk handler: real handler/operator/protocol passed 64 KiB IN/OUT, FIFO, short/error, "
                 "queued/active unlink, deferred disconnect and submit-failure ownership (ASan/UBSan)\n";
}
