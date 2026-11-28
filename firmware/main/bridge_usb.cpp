#include "bridge_usb.h"
#include "bridge_tunnel.h"
#include "esp32_handler/Esp32Server.h"
#include "usbipdcpp/TransportDiagnostics.h"
#include "esp_pthread.h"
#include "esp_log.h"
#include "esp_intr_alloc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include <inttypes.h>
#include <memory>
#include <cstdio>
#include <thread>
#include <usb/usb_host.h>
#include "hal/usb_dwc_ll.h"
#include <spdlog/spdlog.h>
static std::unique_ptr<usbipdcpp::Esp32Server> server;
static void log_transport_diagnostics() {
    static int64_t previous_us=0;
    const int64_t now_us=esp_timer_get_time();
    printf("USB timing: uptime_ms=%" PRId64 " interval_ms=%" PRId64 "\n",
           now_us/1000,previous_us ? (now_us-previous_us)/1000 : 0);
    previous_us=now_us;
    const auto snapshot=usbipdcpp::TransportDiagnostics::consume();
    const auto log_usb=[](const char *name,const auto &s) {
        if(!s.available) { printf("USB timing: %s unavailable\n",name); return; }
        printf("USB timing: %s count=%" PRIu64 " avg_us=%" PRIu64 " max_us=%" PRIu64
               " errors=%" PRIu64 " pending=%u peak=%u lost=%u\n",
               name,s.count,s.count ? s.total_us/s.count : UINT64_C(0),s.max_us,s.errors,
               (unsigned)s.pending,(unsigned)s.max_pending,(unsigned)s.lost);
    };
    log_usb("native_attempt",snapshot.native_control);
    log_usb("response_queue_write",snapshot.ret_submit);
    bridge_tunnel_diagnostics_t tunnel={};
    if(bridge_tunnel_take_diagnostics(&tunnel)) {
        const auto log_tls=[](const char *name,const bridge_tunnel_latency_stats_t &s) {
            printf("USB timing: %s count=%" PRIu64 " avg_us=%" PRIu64 " max_us=%" PRIu64
                   " errors=%" PRIu64 " bytes=%" PRIu64 " retries=%" PRIu64 " lost=%" PRIu64 "\n",
                   name,s.count,s.count ? s.total_us/s.count : UINT64_C(0),s.max_us,s.errors,
                   s.bytes,s.write_retry,s.lost);
        };
        log_tls("tls_to_local_buffer",tunnel.tls_to_local);
        log_tls("local_to_tls_buffer",tunnel.local_to_tls);
    } else printf("USB timing: tunnel unavailable\n");
    wifi_ap_record_t ap={};
    wifi_ps_type_t ps=WIFI_PS_NONE;
    const esp_err_t ap_error=esp_wifi_sta_get_ap_info(&ap);
    const esp_err_t ps_error=esp_wifi_get_ps(&ps);
    if(ap_error==ESP_OK && ps_error==ESP_OK)
        printf("USB WiFi: rssi_dbm=%d channel=%u ps=%s\n",(int)ap.rssi,(unsigned)ap.primary,
               ps==WIFI_PS_NONE ? "none" : ps==WIFI_PS_MIN_MODEM ? "min" : "max");
    else printf("USB WiFi: ap_error=%s ps_error=%s\n",esp_err_to_name(ap_error),esp_err_to_name(ps_error));
}
void bridge_usb_log_devices() {
    if (!server) return;
    log_transport_diagnostics();
    usb_host_lib_info_t info={};
    const esp_err_t err=usb_host_lib_info(&info);
    if(err!=ESP_OK) {
        printf("USB probe: host_info_error=%s\n",esp_err_to_name(err));
        return;
    }
    const auto devices=server->list_device_snapshots();
    printf("USB probe: enumerated=%d clients=%d exported=%u\n",
           info.num_devices,info.num_clients,(unsigned)devices.size());
    printf("USB memory: dma_free=%u dma_largest=%u psram_free=%u\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    // Read HPRT once: do not write/acknowledge its write-one-to-clear event bits.
    usb_dwc_hprt_reg_t port={};
    port.val=USB_DWC_LL_GET_HW(0)->hprt_reg.val;
    printf("USB port: connected=%u enabled=%u lines=%u power_bit=%u reset=%u overcurrent=%u\n",
           (unsigned)port.prtconnsts,(unsigned)port.prtena,(unsigned)port.prtlnsts,
           (unsigned)port.prtpwr,(unsigned)port.prtrst,(unsigned)port.prtovrcurract);
    for(const auto &device:devices) {
        printf("USB probe: busid=%s VID=%04x PID=%04x in_use=%d\n",
               device.busid.c_str(),(unsigned)device.vendor_id,
               (unsigned)device.product_id,(int)device.in_use);
    }
}
static void host_events(void *) {
    for (;;) {
        uint32_t flags=0;
        esp_err_t err=usb_host_lib_handle_events(portMAX_DELAY,&flags);
        if(err!=ESP_OK) { ESP_LOGE("usb_bridge","Host events: %s",esp_err_to_name(err)); vTaskDelay(pdMS_TO_TICKS(100)); }
        if(flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}
esp_err_t bridge_usb_start() {
    spdlog::set_level(spdlog::level::warn);
    usb_host_config_t cfg={};
    cfg.intr_flags=ESP_INTR_FLAG_LEVEL1;
    esp_err_t err=usb_host_install(&cfg);
    if(err!=ESP_OK) return err;
    if(xTaskCreatePinnedToCore(host_events,"usb_events",4096,nullptr,10,nullptr,1)!=pdPASS) {
        usb_host_uninstall(); return ESP_ERR_NO_MEM;
    }
    server=std::make_unique<usbipdcpp::Esp32Server>();
    server->init_client();
    asio::ip::tcp::endpoint endpoint(asio::ip::make_address("127.0.0.1"),3240);
    auto ec=server->start(endpoint);
    if(ec) { ESP_LOGE("usb_bridge","USB/IP listener failed (%d)",ec.value()); return ESP_FAIL; }
    return ESP_OK;
}
