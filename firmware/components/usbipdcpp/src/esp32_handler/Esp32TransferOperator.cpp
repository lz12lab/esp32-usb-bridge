#include "esp32_handler/Esp32TransferOperator.h"

#include <algorithm>
#include <cstring>
#include <new>
#include "esp32_handler/ControlTransferLengths.h"
#include "esp32_handler/TransferBudget.h"
#include <esp_heap_caps.h>
#include <esp_private/esp_cache_private.h>
#include <esp_log.h>

#include "esp32_handler/Esp32DeviceHandler.h"
#include "usbipdcpp/constant.h"
#include "usbipdcpp/utils/SmallVector.h"

namespace usbipdcpp
{

namespace
{

void log_heap_diag(const char* tag)
{
    SPDLOG_INFO("{} heap: free={}, min_free={}, dma_free={}, dma_max_block={}, psram_free={}, psram_max_block={}", tag,
                esp_get_free_heap_size(), esp_get_minimum_free_heap_size(),
                heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
                heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

constexpr const char* TAG = "Esp32TransferOperator";
constexpr std::size_t dma_chunk_bytes = 16 * 1024;
constexpr std::size_t max_request_bytes = 1024 * 1024;
TransferBudget transfer_budget(48 * 1024, 16);
TransferBudget staging_budget(2 * 1024 * 1024, 16);
TransferBudget request_budget(0, 16);

} // anonymous namespace

Esp32TransferOperator::Esp32TransferOperator()
{
}

// ========== transfer_handle 操作实现 ==========

void* Esp32TransferOperator::alloc_transfer_handle(std::size_t buffer_length, int num_iso_packets,
                                                   const UsbIpHeaderBasic& header,
                                                   const SetupPacket& setup_packet)
{
    bool is_control = (header.ep == 0);
    bool is_in = (header.direction == static_cast<std::uint32_t>(UsbIpDirection::In));

    const auto endpoint = static_cast<std::uint8_t>(header.ep) | (is_in ? 0x80 : 0);
    const bool staged = buffer_length > dma_chunk_bytes;
    const auto type = endpoint_type_map_.find(endpoint);
    if (buffer_length > max_request_bytes || num_iso_packets != 0 ||
        (staged && (is_control || type == endpoint_type_map_.end() ||
                    type->second != static_cast<std::uint8_t>(EndpointAttributes::Bulk)))) {
        SPDLOG_ERROR("unsupported USB transfer: ep={}, bytes={}, iso_packets={}",
                     endpoint, buffer_length, num_iso_packets);
        return nullptr;
    }
    if (!request_budget.reserve(0)) return nullptr;
    auto* handle = new (std::nothrow) Esp32Transfer(buffer_length, endpoint);
    if (!handle) {
        request_budget.release(0);
        return nullptr;
    }
    if (staged) {
        if (!staging_budget.reserve(buffer_length)) {
            free_transfer_handle(handle);
            return nullptr;
        }
        handle->staging_ = static_cast<std::uint8_t*>(
                heap_caps_malloc(buffer_length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!handle->staging_) {
            staging_budget.release(buffer_length);
            free_transfer_handle(handle);
            return nullptr;
        }
        // DMA is allocated only when this logical request reaches the head of
        // its endpoint FIFO. Queued requests and pending replies only use PSRAM.
        return handle;
    }

    std::size_t actual_buffer_length = buffer_length;

    if (is_control) {
        // 控制 IN 的数据阶段也须按 EP0 MPS 对齐；setup 的 8 字节单独相加。
        // 保留客户端 buffer_length 的容量，wLength 仍由 receive_urb 校验。
        const auto it = endpoint_mps_map_.find(0x80);
        const auto mps = it != endpoint_mps_map_.end() ? it->second : 0;
        actual_buffer_length = USB_SETUP_PACKET_SIZE +
                esp32_control_data_bytes(buffer_length, setup_packet.is_in(), mps);
    }
    else if (is_in && buffer_length > 0 && num_iso_packets == 0) {
        // Bulk/Interrupt IN 传输：需要对齐到 MPS。ISO 跳过：usbh 的
        // transfer_check_usb_compliance 要求 ISO 的 num_bytes 精确等于各包
        // num_bytes 之和，对齐会致提交失败（依据 ESP-IDF v5.5 usbh.c）
        auto it = endpoint_mps_map_.find(static_cast<std::uint8_t>(header.ep | 0x80));
        if (it != endpoint_mps_map_.end() && it->second > 0) {
            std::uint16_t mps = it->second;
            if (actual_buffer_length % mps != 0) {
                actual_buffer_length = ((actual_buffer_length + mps - 1) / mps) * mps;
            }
        }
    }

    SPDLOG_DEBUG("alloc_transfer_handle: buffer_length={}, num_iso_packets={}, ep={}, is_control={}, actual={}",
                 buffer_length, num_iso_packets, header.ep, is_control, actual_buffer_length);

    // 零长度非控制传输是合法的（例如 bulk OUT length=0）：usb_private.c 的
    // urb_alloc 用 heap_caps_malloc 分配数据缓冲区，而 heap_caps_base.c 的
    // heap_caps_aligned_alloc_base 对 size==0 直接返回 NULL（ESP-IDF v5.5），
    // 会把合法请求当成内存不足断开整个会话。只放大分配大小，num_bytes 仍由
    // receive_urb 按实际长度设置（与 libusb 后端 malloc(0) 改 malloc(1) 同理）
    const std::size_t alloc_length = actual_buffer_length > 0 ? actual_buffer_length : 1;
    esp_err_t err = allocate_native(*handle, alloc_length);
    if (err != ESP_OK) [[unlikely]] {
        SPDLOG_ERROR("usb_host_transfer_alloc failed: {}, alloc={}（请求长度 {}）", esp_err_to_name(err),
                     alloc_length, actual_buffer_length);
        log_heap_diag(TAG);
        free_transfer_handle(handle);
        return nullptr;
    }
    // 按 CMD_SUBMIT header 落库端点地址（ep 号 | 方向位，header.ep 已由协议层
    // 校验 ≤ 0x7F）：协议解析阶段（from_socket → recv_transfer_data）早于
    // receive_urb 设置 bEndpointAddress，而 usb_host_transfer_alloc 清零分配
    // （urb_alloc 用 calloc），此刻不写地址则 recv 无法区分控制/非控制传输。
    // receive_urb 提交前会按解析出的真实端点覆盖此值（两者正常情况下一致，
    // 客户端方向与端点矛盾时以真实端点为准，方向判断只影响线上数据收发）
    handle->set_endpoint(endpoint);
    // ISO 传输在这里记录客户端的 transfer_buffer_length：receive_urb 之前
    // recv_transfer_data 需要用它校验描述符总长。usb_private.c 的 urb_alloc
    // 把 data_buffer_size 按缓存对齐 ALIGN_UP 放大，不能当客户端长度用；
    // num_bytes 是 usb_transfer_t 的普通字段（usb_types_stack.h），此处写入，
    // receive_urb 提交前会覆盖成 transfer_buffer_length（两者相等）
    return handle;
}

esp_err_t Esp32TransferOperator::allocate_native(Esp32Transfer& transfer, std::size_t bytes)
{
    if (transfer.native_) return ESP_OK;
    // Match usb_private.c's allocation rounding and reserve before asking the
    // hardware allocator, so even a rejected fourth chunk cannot exceed 48 KiB.
    std::size_t alignment = 0;
    auto err = esp_cache_get_alignment(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_CACHE_ALIGNED,
                                       &alignment);
    if (err != ESP_OK) return err;
    const auto alloc_bytes = std::max(bytes, std::size_t{1});
    const auto budget_bytes = alignment == 0 ? alloc_bytes :
            ((alloc_bytes + alignment - 1) / alignment) * alignment;
    if (!transfer_budget.reserve(budget_bytes)) return ESP_ERR_NO_MEM;
    usb_transfer_t* native = nullptr;
    err = usb_host_transfer_alloc(alloc_bytes, 0, &native);
    if (err != ESP_OK) {
        transfer_budget.release(budget_bytes);
        return err;
    }
    if (native->data_buffer_size > budget_bytes) {
        usb_host_transfer_free(native);
        transfer_budget.release(budget_bytes);
        return ESP_ERR_INVALID_SIZE;
    }
    transfer.native_ = native;
    transfer.native_budget_bytes_ = budget_bytes;
    native->bEndpointAddress = transfer.endpoint();
    return ESP_OK;
}

esp_err_t Esp32TransferOperator::prepare_bulk_chunk(Esp32Transfer& transfer, std::uint16_t mps,
                                                    std::uint32_t native_flags)
{
    if (!transfer.is_staged() || !transfer.progress_.prepare(dma_chunk_bytes, mps, transfer.is_in()))
        return ESP_ERR_INVALID_ARG;
    auto err = allocate_native(transfer, dma_chunk_bytes);
    if (err != ESP_OK) return err;
    auto* native = transfer.native();
    native->num_bytes = static_cast<int>(transfer.chunk_submitted());
    native->actual_num_bytes = 0;
    native->status = USB_TRANSFER_STATUS_COMPLETED;
    native->flags = native_flags;
    if (transfer.is_in() || !transfer.progress_.final_chunk())
        native->flags &= ~USB_TRANSFER_FLAG_ZERO_PACK;
    if (!transfer.is_in()) {
        std::memcpy(native->data_buffer, transfer.data() + transfer.completed(), transfer.chunk_requested());
    }
    return ESP_OK;
}

esp_err_t Esp32TransferOperator::complete_bulk_chunk(Esp32Transfer& transfer, bool& more)
{
    more = false;
    auto* native = transfer.native();
    if (!transfer.is_staged() || !native) return ESP_ERR_INVALID_ARG;
    // Error/cancel callbacks do not establish that the DMA buffer contains valid
    // new bytes. Keep only the previously completed chunks in the response.
    if (native->status != USB_TRANSFER_STATUS_COMPLETED) return ESP_OK;
    if (native->actual_num_bytes < 0 ||
        static_cast<std::size_t>(native->actual_num_bytes) > transfer.chunk_submitted())
        return ESP_ERR_INVALID_SIZE;
    const auto actual = static_cast<std::size_t>(native->actual_num_bytes);
    const auto copy_bytes = std::min(actual, transfer.chunk_requested());
    if (transfer.is_in() && copy_bytes > 0)
        std::memcpy(transfer.data() + transfer.completed(), native->data_buffer, copy_bytes);
    more = transfer.progress_.complete(actual);
    return ESP_OK;
}

void Esp32TransferOperator::release_native(Esp32Transfer& transfer)
{
    if (!transfer.native_) return;
    auto* native = transfer.native_;
    const auto bytes = transfer.native_budget_bytes_;
    transfer.native_ = nullptr;
    transfer.native_budget_bytes_ = 0;
    usb_host_transfer_free(native);
    transfer_budget.release(bytes);
}

std::size_t Esp32TransferOperator::get_actual_length(void* transfer_handle)
{
    auto* transfer = static_cast<Esp32Transfer*>(transfer_handle);
    if (transfer->is_staged()) return transfer->completed();
    auto* trx = transfer->native();
    // 控制传输的 actual_num_bytes 包含 setup 的 8 字节：hcd_dwc.c 的
    // _buffer_parse_ctrl 用 actual = num_bytes - rem_len（num_bytes 含
    // setup），无数据阶段时直接写 sizeof(usb_setup_packet_t)。本接口与
    // libusb 的 actual_length（数据阶段长度）语义对齐，必须扣掉；
    // transfer_callback 里有同样的处理。无数据阶段时 actual 恰为 8，
    // 扣完是 0，不能因为"没有大于 8"就把 8 当成数据长度返回
    if ((trx->bEndpointAddress & 0x7F) == 0) {
        return trx->actual_num_bytes > USB_SETUP_PACKET_SIZE
                       ? static_cast<std::size_t>(trx->actual_num_bytes - USB_SETUP_PACKET_SIZE)
                       : 0;
    }
    return trx->actual_num_bytes;
}

bool Esp32TransferOperator::transfer_is_in(void* transfer_handle)
{
    auto* transfer = static_cast<Esp32Transfer*>(transfer_handle);
    // 方向以端点地址的方向位为准。地址在 alloc_transfer_handle 时按 CMD_SUBMIT
    // 的 direction 落库，传输回调前 receive_urb 又按解析出的真实端点覆盖，
    // 因此查询时刻（RET_SUBMIT::to_socket，回调已执行）读到的必是真实方向。
    // 协议层按它决定回发长度：IN 回发 actual_length，OUT 恒 0（OUT 数据不回发）
    return transfer->is_in();
}

usbipdcpp::UsbIpIsoPacketDescriptor
Esp32TransferOperator::get_iso_descriptor(void* transfer_handle, int index)
{
    auto* trx = static_cast<Esp32Transfer*>(transfer_handle)->native();
    auto& iso = trx->isoc_packet_desc[index];
    // ISO 包在 buffer 中连续存放，offset = 前面所有包的 num_bytes 累加
    unsigned offset = 0;
    for (int i = 0; i < index; i++) {
        offset += trx->isoc_packet_desc[i].num_bytes;
    }
    return UsbIpIsoPacketDescriptor{
            .offset = offset,
            .length = static_cast<std::uint32_t>(iso.num_bytes),
            .actual_length = static_cast<std::uint32_t>(iso.actual_num_bytes),
            .status = static_cast<std::uint32_t>(Esp32DeviceHandler::trxstat2error(iso.status)),
    };
}

void Esp32TransferOperator::set_iso_descriptor(void* transfer_handle, int index,
                                               const UsbIpIsoPacketDescriptor& desc)
{
    auto* trx = static_cast<Esp32Transfer*>(transfer_handle)->native();
    auto& iso = trx->isoc_packet_desc[index];
    iso.status = Esp32DeviceHandler::error2trxstat(desc.status);
    iso.actual_num_bytes = desc.actual_length;
    iso.num_bytes = desc.length;
}

void Esp32TransferOperator::free_transfer_handle(void* transfer_handle)
{
    auto* transfer = static_cast<Esp32Transfer*>(transfer_handle);
    release_native(*transfer);
    if (transfer->staging_) {
        heap_caps_free(transfer->staging_);
        staging_budget.release(transfer->requested());
    }
    delete transfer;
    request_budget.release(0);
}

void Esp32TransferOperator::send_transfer_data(void* handle, asio::ip::tcp::socket& sock,
                                               std::size_t length,
                                               std::error_code& ec)
{
    auto* transfer = static_cast<Esp32Transfer*>(handle);
    if (transfer->is_staged()) {
        if (length > transfer->completed()) {
            ec = std::make_error_code(std::errc::invalid_argument);
            return;
        }
        if (length > 0) asio::write(sock, asio::buffer(transfer->data(), length), ec);
        return;
    }
    auto* trx = transfer->native();
    if (trx->num_isoc_packets > 0) {
        // ISO：发送描述符数组 + IN 数据（参考 LibusbTransferOperator 同逻辑）。
        // offset: buffer 中的包槽位偏移（pkt.num_bytes 步长，槽位大小由客户端
        // CMD_SUBMIT 的描述符 length 决定），同时用于数据读取和描述符 offset 字段。
        // 只对 IN 方向发送数据：与内核 stub_tx.c 一致（ISO 的 transfer buffer
        // 分支全部要求 usb_pipein），vhci 侧对 OUT 传输也不读数据；OUT 方向只发
        // 描述符。vhci 按 header 的 number_of_packets 读取描述符，不发会错位。
        // length 已由协议层按方向算好（transfer_is_in 查询，OUT 恒传 0，
        // 见 RET_SUBMIT::to_socket），这里只按 length > 0 决定是否发数据，
        // 不再自行判断方向
        bool need_to_send_buffer = (length > 0);
        std::uint32_t offset = 0;
        SmallVector<asio::const_buffer, 130> buffers;
        SmallVector<decltype(UsbIpIsoPacketDescriptor{}.to_bytes()), 130> desc_bytes;
        for (int i = 0; i < trx->num_isoc_packets; i++) {
            auto &pkt = trx->isoc_packet_desc[i];
            if (need_to_send_buffer)
                buffers.push_back(asio::buffer(trx->data_buffer + offset, pkt.actual_num_bytes));
            UsbIpIsoPacketDescriptor desc{
                    .offset = offset,
                    .length = static_cast<std::uint32_t>(pkt.num_bytes),
                    .actual_length = static_cast<std::uint32_t>(pkt.actual_num_bytes),
                    .status = static_cast<std::uint32_t>(Esp32DeviceHandler::trxstat2error(pkt.status)),
            };
            desc_bytes.push_back(desc.to_bytes());
            offset += pkt.num_bytes;
        }
        for (auto &bytes: desc_bytes) {
            buffers.push_back(asio::buffer(bytes));
        }
        asio::write(sock, buffers, ec);
    }
    else if (length > 0) {
        // 控制传输使用端点 0（地址 0x00 或 0x80），需要跳过 setup 包。
        // 本函数在传输回调（receive_urb 已设置 bEndpointAddress）之后调用，
        // 端点地址此时必已填好，可直接按它判断
        auto offset = ((trx->bEndpointAddress & 0x7F) == 0) ? USB_SETUP_PACKET_SIZE : 0;
        asio::write(sock, asio::buffer(reinterpret_cast<const char*>(trx->data_buffer) + offset, length), ec);
    }
}

void Esp32TransferOperator::recv_transfer_data(void* handle, asio::ip::tcp::socket& sock,
                                               std::size_t length,
                                               std::error_code& ec)
{
    auto* transfer = static_cast<Esp32Transfer*>(handle);
    if (length > transfer->requested()) {
        ec = std::make_error_code(std::errc::invalid_argument);
        return;
    }
    if (transfer->is_staged()) {
        if (length > 0) asio::read(sock, asio::buffer(transfer->data(), length), ec);
        return;
    }
    auto* trx = transfer->native();
    // 控制传输 buffer 前 8 字节留给 setup 包（alloc 时多分配了
    // USB_SETUP_PACKET_SIZE），由后续 receive_urb 填入；此处从偏移 8 开始
    // 读取数据阶段内容。bEndpointAddress 已由 alloc_transfer_handle 按
    // CMD_SUBMIT header 的 ep+direction 落库（见该函数注释），可据此判断
    // 是否控制传输（recv 自身无法用其他字段推断：usbh 提交前不设置任何
    // 传输类型/端点信息，transfer 结构由 calloc 清零分配）
    auto offset = ((trx->bEndpointAddress & 0x7F) == 0) ? USB_SETUP_PACKET_SIZE : 0;
    // 零长度 URB 没有数据阶段（例如 bulk OUT length=0，合法请求），
    // asio::read 读 0 字节会立即返回，这里显式跳过只是为了不构造空 buffer
    if (length > 0) {
        asio::read(sock, asio::buffer(static_cast<std::uint8_t*>(trx->data_buffer) + offset, length), ec);
        if (ec)
            return;
    }

    // 校验并读取 ISO 描述符：length/actual_length 是客户端可控字段，必须验证
    // 才能写入 usb_transfer——usb_host 按 num_bytes 从缓冲区读写数据，length
    // 总和超过客户端提交的 transfer_buffer_length 会读写未从 socket 读入的
    // 区域（usb_private.c 的 urb_alloc 把 data_buffer_size 按缓存对齐 ALIGN_UP
    // 放大，不能用它当上界），actual_length 超过 length 则包数据溢出。不合法
    // 拒绝整个命令（调用方 ec 非空时抛异常断开连接）
    std::uint64_t total_length = 0;
    for (int i = 0; i < trx->num_isoc_packets; i++) {
        UsbIpIsoPacketDescriptor iso_desc{};
        iso_desc.from_socket(sock);
        // 校验写成 total_length + length > trx->num_bytes：若写成
        // length > num_bytes - total_length，total_length 超过 num_bytes 时
        // 无符号减法会下溢成巨大值、校验失效（前序校验保证 total_length 恒
        // ≤ num_bytes，实际不会触发，但可读性差）
        if (iso_desc.actual_length > iso_desc.length ||
            total_length + iso_desc.length > static_cast<std::uint64_t>(trx->num_bytes)) [[unlikely]] {
            SPDLOG_ERROR("ISO 描述符非法：包 {} length={} actual_length={}（剩余缓冲 {}）",
                         i, iso_desc.length, iso_desc.actual_length,
                         static_cast<std::uint64_t>(trx->num_bytes) - total_length);
            ec = std::make_error_code(std::errc::invalid_argument);
            return;
        }
        total_length += iso_desc.length;
        // 客户端描述符里的 offset 被丢弃（set_iso_descriptor 不写它）：ESP32
        // 的 isoc_packet_desc 没有 offset 字段（buffer 布局隐式连续），发送端
        // 的 offset 由 send_transfer_data 按 num_bytes 累加自行计算，恶意或
        // 错误的 offset 无法影响服务器的数据定位。协议线格式数据本来就是
        // 紧凑的（内核 usbip_common.c 的 usbip_alloc_iso_desc_pdu 按 length
        // 连续累加），不存在带间隙的线上布局
        set_iso_descriptor(handle, i, iso_desc);
    }
}

} // namespace usbipdcpp
