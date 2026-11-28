#pragma once
#include <cstddef>
#include <cstdint>
#include <stdexcept>

using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0;
inline constexpr esp_err_t ESP_ERR_NO_MEM = 0x101;
inline constexpr esp_err_t ESP_ERR_INVALID_ARG = 0x102;
inline constexpr esp_err_t ESP_ERR_INVALID_SIZE = 0x104;
inline constexpr esp_err_t ESP_ERR_NOT_FOUND = 0x105;
inline constexpr esp_err_t ESP_ERR_INVALID_RESPONSE = 0x108;
inline constexpr int USB_SETUP_PACKET_SIZE = 8;
inline constexpr unsigned USB_TRANSFER_FLAG_ZERO_PACK = 1;
using usb_device_handle_t = void*;
using usb_host_client_handle_t = void*;
enum usb_transfer_status_t {
    USB_TRANSFER_STATUS_COMPLETED, USB_TRANSFER_STATUS_ERROR,
    USB_TRANSFER_STATUS_TIMED_OUT, USB_TRANSFER_STATUS_CANCELED,
    USB_TRANSFER_STATUS_STALL, USB_TRANSFER_STATUS_OVERFLOW,
    USB_TRANSFER_STATUS_NO_DEVICE,
};
enum usb_transfer_type_t {
    USB_TRANSFER_TYPE_CTRL, USB_TRANSFER_TYPE_ISOCHRONOUS,
    USB_TRANSFER_TYPE_BULK, USB_TRANSFER_TYPE_INTR,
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
struct usb_setup_packet_t {
    std::uint8_t bmRequestType, bRequest;
    std::uint16_t wValue, wIndex, wLength;
};
struct usb_device_info_t {
    struct { usb_device_handle_t dev_hdl; std::uint8_t port_num; } parent;
};
struct usb_config_desc_t { std::uint16_t wTotalLength; std::uint8_t bNumInterfaces; };
struct usb_intf_desc_t { std::uint8_t bInterfaceNumber, bNumEndpoints; };
struct usb_ep_desc_t { std::uint8_t bEndpointAddress; };

esp_err_t usb_host_transfer_alloc(std::size_t, int, usb_transfer_t**);
esp_err_t usb_host_transfer_free(usb_transfer_t*);
esp_err_t usb_host_transfer_submit(usb_transfer_t*);
esp_err_t usb_host_transfer_submit_control(usb_host_client_handle_t, usb_transfer_t*);
esp_err_t usb_host_endpoint_halt(usb_device_handle_t, std::uint8_t);
esp_err_t usb_host_endpoint_flush(usb_device_handle_t, std::uint8_t);
esp_err_t usb_host_endpoint_clear(usb_device_handle_t, std::uint8_t);
esp_err_t usb_host_device_info(usb_device_handle_t, usb_device_info_t*);
esp_err_t usb_host_interface_claim(usb_host_client_handle_t, usb_device_handle_t, int, int);
esp_err_t usb_host_interface_release(usb_host_client_handle_t, usb_device_handle_t, int);
esp_err_t usb_host_get_active_config_descriptor(usb_device_handle_t, const usb_config_desc_t**);
const usb_intf_desc_t* usb_parse_interface_descriptor(const usb_config_desc_t*, int, int, int*);
const usb_ep_desc_t* usb_parse_endpoint_descriptor_by_index(const usb_intf_desc_t*, int, int, int*);
#define ESP_ERROR_CHECK(expr) do { if ((expr) != ESP_OK) throw std::runtime_error("ESP_ERROR_CHECK"); } while (false)
