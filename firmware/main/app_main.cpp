#include "bridge_platform.h"
#include "bridge_tunnel.h"
#include "bridge_discovery.h"
#include "bridge_usb.h"
#include "esp_log.h"
#include "esp_pthread.h"
#include "esp_heap_caps.h"
#include <thread>
#include <exception>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static void run() {
    esp_err_t error=bridge_platform_init();
    if(error!=ESP_OK) { ESP_LOGE("bridge","Configuration failed: %s",esp_err_to_name(error)); return; }
    error=bridge_network_start();
    if(error!=ESP_OK) { ESP_LOGE("bridge","Network start failed: %s",esp_err_to_name(error)); return; }
    if(bridge_is_configured()) {
        error=bridge_usb_start();
        if(error==ESP_OK) error=bridge_tunnel_start();
        if(error==ESP_OK) error=bridge_discovery_start();
        if(error!=ESP_OK) { ESP_LOGE("bridge","USB tunnel unavailable: %s",esp_err_to_name(error)); return; }
    }
    unsigned ticks=0;
    for (;;) {
        bridge_platform_tick();
        ++ticks;
        if(ticks%5==0) bridge_usb_log_devices();
        if(ticks%60==0) {
            ESP_LOGI("bridge","RAM internal=%u DMA-largest=%u PSRAM=%u",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
extern "C" void app_main() {
    esp_pthread_cfg_t cfg=esp_pthread_get_default_config();
    cfg.stack_size=12288;
    cfg.thread_name="bridge_main";
    esp_pthread_set_cfg(&cfg);
    // spdlog's thread identity requires a pthread-created task on ESP-IDF.
    std::thread worker([] { try { run(); } catch(const std::exception &) { ESP_LOGE("bridge","Initialization failed"); } });
    worker.join();
}
