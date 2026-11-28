#pragma once

#include <cstddef>
#include <cstdint>

using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0;
inline constexpr esp_err_t ESP_ERR_NO_MEM = 0x101;
inline constexpr esp_err_t ESP_ERR_INVALID_ARG = 0x102;
inline constexpr esp_err_t ESP_ERR_INVALID_SIZE = 0x104;
inline constexpr int USB_SETUP_PACKET_SIZE = 8;
inline constexpr std::uint32_t USB_TRANSFER_FLAG_ZERO_PACK = 1;
using usb_device_handle_t = void*;
enum usb_transfer_status_t {
    USB_TRANSFER_STATUS_COMPLETED,
    USB_TRANSFER_STATUS_ERROR,
    USB_TRANSFER_STATUS_CANCELED,
    USB_TRANSFER_STATUS_STALL,
    USB_TRANSFER_STATUS_NO_DEVICE,
};
struct usb_isoc_packet_desc_t {
    int num_bytes;
    int actual_num_bytes;
    usb_transfer_status_t status;
};
struct usb_transfer_t {
    std::uint8_t* const data_buffer;
    const std::size_t data_buffer_size;
    int num_bytes;
    int actual_num_bytes;
    std::uint32_t flags;
    usb_device_handle_t device_handle;
    std::uint8_t bEndpointAddress;
    usb_transfer_status_t status;
    std::uint32_t timeout_ms;
    void (*callback)(usb_transfer_t*);
    void* context;
    const int num_isoc_packets;
    usb_isoc_packet_desc_t isoc_packet_desc[1];
};

esp_err_t usb_host_transfer_alloc(std::size_t bytes, int iso_packets, usb_transfer_t** result);
esp_err_t usb_host_transfer_free(usb_transfer_t* transfer);

