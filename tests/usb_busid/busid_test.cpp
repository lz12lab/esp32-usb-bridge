#include "esp32_handler/tools.h"

#include <cstdio>

struct usb_device {
    usb_device_info_t info;
};

esp_err_t usb_host_device_info(usb_device_handle_t device, usb_device_info_t *info) {
    if (!device || !info)
        return ESP_ERR_INVALID_ARG;
    *info = device->info;
    return ESP_OK;
}

int main() {
    // IDF 5.5.2 hub.c creates root devices with dev_tree_node_new(NULL, 0, ...).
    // USB/IP exposes that single physical root port as port 1. Hub ports are
    // already numbered from 1 and must retain their original numbers.
    usb_device root{{.parent = {nullptr, 0}}};
    usb_device child_port_1{{.parent = {&root, 1}}};
    usb_device child_port_2{{.parent = {&root, 2}}};
    usb_device child_port_7{{.parent = {&root, 7}}};
    usb_device grandchild_port_4{{.parent = {&child_port_2, 4}}};

    struct TestCase {
        const char *name;
        usb_device_handle_t device;
        const char *expected;
    };
    const TestCase cases[] = {
        {"direct root device", &root, "1-1"},
        {"hub port 1 preserved", &child_port_1, "1-1.1"},
        {"hub port 2 preserved", &child_port_2, "1-1.2"},
        {"hub port 7 preserved", &child_port_7, "1-1.7"},
        {"nested hub topology preserved", &grandchild_port_4, "1-1.2.4"},
    };

    unsigned failures = 0;
    for (const auto &test : cases) {
        const auto actual = usbipdcpp::esp32_get_device_busid(test.device);
        if (actual != test.expected) {
            std::fprintf(stderr, "FAIL %s: expected %s, got %s\n",
                         test.name, test.expected, actual.c_str());
            ++failures;
        }
    }
    if (failures)
        return 1;
    std::puts("USB busid tests passed (5 cases)");
    return 0;
}
