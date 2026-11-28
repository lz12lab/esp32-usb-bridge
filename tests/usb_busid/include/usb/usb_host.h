#pragma once

#include <cstdint>

// Host-only stand-ins for the ESP-IDF USB types used by tools.h.
struct usb_device;
using usb_device_handle_t = usb_device *;
using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0;
inline constexpr esp_err_t ESP_ERR_INVALID_ARG = 0x102;

enum usb_speed_t { USB_SPEED_LOW, USB_SPEED_FULL, USB_SPEED_HIGH };
struct usb_str_desc_t;
struct usb_parent_dev_info_t {
    usb_device_handle_t dev_hdl;
    std::uint8_t port_num;
};
struct usb_device_info_t {
    usb_parent_dev_info_t parent;
    usb_speed_t speed;
    std::uint8_t dev_addr;
    std::uint8_t bMaxPacketSize0;
    std::uint8_t bConfigurationValue;
    const usb_str_desc_t *str_desc_manufacturer;
    const usb_str_desc_t *str_desc_product;
    const usb_str_desc_t *str_desc_serial_num;
};

esp_err_t usb_host_device_info(usb_device_handle_t device, usb_device_info_t *info);
