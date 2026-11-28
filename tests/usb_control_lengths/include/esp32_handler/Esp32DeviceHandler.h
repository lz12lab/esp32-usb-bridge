#pragma once

#include <usb/usb_host.h>

// The real transfer operator only references these status adapters for ISO.
// ISO is rejected by this backend and is outside these control-transfer tests.
namespace usbipdcpp {
struct Esp32DeviceHandler {
    static int trxstat2error(usb_transfer_status_t) { return 0; }
    static usb_transfer_status_t error2trxstat(int) { return USB_TRANSFER_STATUS_COMPLETED; }
};
}

