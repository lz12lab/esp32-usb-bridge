#include "bridge_platform.h"
#include "platform_validation.h"
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "bootloader_random.h"
#include "cJSON.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "mbedtls/ecp.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"
#include "microlink.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "bridge_platform";
static bridge_config_t config;
static SemaphoreHandle_t pairing_mutex;
static bridge_pair_gate_t pairing_gate;
static char device_id[13], device_hostname[32];
typedef struct { bridge_config_t config; uint32_t registered; } persisted_config_t;
static bool registered; /* Only coordinator mutates after initialization. */
static bool configured, setup_mode, wifi_up, tail_started, needs_rebind;
static int64_t next_wifi_attempt;
static unsigned wifi_backoff = 1;
static atomic_int pending_network_event;
static atomic_bool restart_requested;
static int64_t next_tail_attempt;
static bool sntp_started;
static int64_t next_clock_notice;
static microlink_state_t last_tail_state = ML_STATE_IDLE;
static char tail_ip[16];
static const char *SETUP_SSID = "Lz12-USB-BRG";
static const char *SETUP_PASSWORD = "lz123456";
static httpd_handle_t server;
static microlink_t *tail;
static esp_netif_t *station;
extern const unsigned char setup_html[] asm("_binary_web_setup_html_start");

const bridge_config_t *bridge_config(void) { return &config; }
bool bridge_is_configured(void) { return configured && !setup_mode; }
const char *bridge_tailnet_ip(void) { return tail_ip; }
static int rng(void *ctx, unsigned char *out, size_t len) {
    (void)ctx; esp_fill_random(out, len); return 0;
}
static void hex(const unsigned char *input, size_t len, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) { out[i*2] = digits[input[i] >> 4]; out[i*2+1] = digits[input[i] & 15]; }
    out[len*2] = 0;
}
static esp_err_t persist_record(const bridge_config_t *value, bool enrolled) {
    persisted_config_t *record = calloc(1, sizeof(*record));
    if (!record) return ESP_ERR_NO_MEM;
    record->config = *value; record->registered = enrolled ? 1 : 0;
    nvs_handle_t h;
    esp_err_t err = nvs_open("usbbridge", NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, "config_v2", record, sizeof(*record));
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    memset(record, 0, sizeof(*record)); free(record);
    return err;
}
static esp_err_t persist(const bridge_config_t *value) { return persist_record(value, false); }
static int persist_registration(void *context) { (void)context; return persist_record(&config, true); }
static void registration_succeeded(void *context) {
    (void)context;
    int err = bridge_record_registration(&registered, true, config.tailscale_key, persist_registration, NULL);
    if (err != ESP_OK)
        ESP_LOGE(TAG, "Enrollment marker storage failed (%d); same-boot key reuse prevented, reboot may require a new auth key", err);
}
static esp_err_t generate_identity(void) {
    mbedtls_pk_context key;
    mbedtls_x509write_cert cert;
    mbedtls_pk_init(&key); mbedtls_x509write_crt_init(&cert);
    int ret = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (!ret) ret = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), rng, NULL);
    if (!ret) ret = mbedtls_pk_write_key_pem(&key, (unsigned char *)config.private_key_pem, sizeof(config.private_key_pem));
    unsigned char bytes[32]; esp_fill_random(bytes, sizeof(bytes)); hex(bytes, sizeof(bytes), config.token);
    esp_fill_random(bytes, sizeof(bytes)); /* Certificate serial is independent of credentials. */
    bytes[0] &= 0x7f; bytes[0] |= 1;
    mbedtls_x509write_crt_set_version(&cert, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&cert, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&cert, &key);
    mbedtls_x509write_crt_set_issuer_key(&cert, &key);
    if (!ret) ret = mbedtls_x509write_crt_set_serial_raw(&cert, bytes, 16);
    if (!ret) ret = mbedtls_x509write_crt_set_subject_name(&cert, "CN=ESP32 USB Bridge");
    if (!ret) ret = mbedtls_x509write_crt_set_issuer_name(&cert, "CN=ESP32 USB Bridge");
    if (!ret) ret = mbedtls_x509write_crt_set_validity(&cert, "20200101000000", "20991231235959");
    if (!ret) ret = mbedtls_x509write_crt_set_basic_constraints(&cert, 0, -1);
    if (!ret) ret = mbedtls_x509write_crt_set_key_usage(&cert, MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    if (!ret) ret = mbedtls_x509write_crt_pem(&cert, (unsigned char *)config.certificate_pem, sizeof(config.certificate_pem), rng, NULL);
    memset(bytes, 0, sizeof(bytes));
    mbedtls_x509write_crt_free(&cert); mbedtls_pk_free(&key);
    return ret ? ESP_FAIL : persist(&config);
}
static bool identity_valid(void) {
    if (!bridge_valid_token(config.token) || !memchr(config.certificate_pem, 0, sizeof(config.certificate_pem)) ||
        !memchr(config.private_key_pem, 0, sizeof(config.private_key_pem))) return false;
    mbedtls_x509_crt cert; mbedtls_pk_context key;
    mbedtls_x509_crt_init(&cert); mbedtls_pk_init(&key);
    int ret = mbedtls_x509_crt_parse(&cert, (const unsigned char *)config.certificate_pem, strlen(config.certificate_pem)+1);
    if (!ret) ret = mbedtls_pk_parse_key(&key, (const unsigned char *)config.private_key_pem,
        strlen(config.private_key_pem)+1, NULL, 0, rng, NULL);
    if (!ret) ret = mbedtls_pk_check_pair(&cert.pk, &key, rng, NULL);
    mbedtls_x509_crt_free(&cert); mbedtls_pk_free(&key);
    return ret == 0;
}
const char *bridge_device_id(void) { return device_id; }
const char *bridge_hostname(void) { return device_hostname; }
bool bridge_lan_subnet(uint32_t *address, uint32_t *netmask) {
    if(!station)return false;
    esp_netif_ip_info_t ip;
    if(esp_netif_get_ip_info(station,&ip)!=ESP_OK || !ip.ip.addr || !ip.netmask.addr)return false;
    *address=ip.ip.addr;*netmask=ip.netmask.addr;return true;
}
static uint32_t pair_now(void) { return (uint32_t)(esp_timer_get_time()/1000); }
uint32_t bridge_pair_begin(void) {
    if(!pairing_mutex)return 0;
    xSemaphoreTake(pairing_mutex,portMAX_DELAY);
    uint32_t owner=bridge_gate_begin(&pairing_gate,pair_now());
    xSemaphoreGive(pairing_mutex);return owner;
}
bridge_pair_status_t bridge_pair_poll(uint32_t owner) {
    xSemaphoreTake(pairing_mutex,portMAX_DELAY);
    bridge_pair_status_t state=bridge_gate_poll(&pairing_gate,owner,pair_now());
    xSemaphoreGive(pairing_mutex);return state;
}
void bridge_pair_end(uint32_t owner) {
    xSemaphoreTake(pairing_mutex,portMAX_DELAY);
    bridge_gate_end(&pairing_gate,owner);xSemaphoreGive(pairing_mutex);
}
bool bridge_pair_pending(void) {
    if(!pairing_mutex)return false;
    xSemaphoreTake(pairing_mutex,portMAX_DELAY);
    bool pending=bridge_gate_current(&pairing_gate,pair_now())!=0;
    xSemaphoreGive(pairing_mutex);return pending;
}
/* Keep recovery available during normal operation; never erase saved credentials. */
static void setup_button_task(void *arg) {
    (void)arg;
    bridge_button_t button = {0};
    uint32_t armed_request=0;
    for (;;) {
        bool pressed=gpio_get_level(GPIO_NUM_0)==0;
        uint32_t now=pair_now();
        if(pressed && !button.held) {
            xSemaphoreTake(pairing_mutex,portMAX_DELAY);
            armed_request=bridge_gate_current(&pairing_gate,now);
            xSemaphoreGive(pairing_mutex);
        }
        bridge_button_event_t event=bridge_button_update(&button,pressed,now);
        if(event==BRIDGE_BUTTON_SHORT) {
            xSemaphoreTake(pairing_mutex,portMAX_DELAY);
            bridge_gate_confirm(&pairing_gate,armed_request,now);
            xSemaphoreGive(pairing_mutex);
            armed_request=0;
        }
        if (event==BRIDGE_BUTTON_LONG) {
            xSemaphoreTake(pairing_mutex,portMAX_DELAY);
            bridge_gate_end(&pairing_gate,bridge_gate_current(&pairing_gate,now));
            xSemaphoreGive(pairing_mutex);
            armed_request=0;
            nvs_handle_t h;
            esp_err_t err = nvs_open("usbbridge", NVS_READWRITE, &h);
            if (err == ESP_OK) {
                err = nvs_set_u8(h, "setup_once", 1);
                if (err == ESP_OK) err = nvs_commit(h);
                nvs_close(h);
            }
            if (err == ESP_OK) {
                printf("BOOT held 5 seconds: restarting into Wi-Fi setup\n");
                vTaskDelay(pdMS_TO_TICKS(150));
                esp_restart();
            }
            ESP_LOGE(TAG, "Cannot save setup request: %s", esp_err_to_name(err));
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
esp_err_t bridge_platform_init(void) {
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) return err; /* Never erase identity automatically. */
    nvs_handle_t h;
    err = nvs_open("usbbridge", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    persisted_config_t *record = calloc(1, sizeof(*record));
    if (!record) { nvs_close(h); return ESP_ERR_NO_MEM; }
    uint8_t force_setup = 0;
    err = nvs_get_u8(h, "setup_once", &force_setup);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        free(record); nvs_close(h); return err;
    }
    if (force_setup) {
        err = nvs_erase_key(h, "setup_once");
        if (err == ESP_OK) err = nvs_commit(h);
        if (err != ESP_OK) { free(record); nvs_close(h); return err; }
    }
    size_t size = sizeof(*record);
    err = nvs_get_blob(h, "config_v2", record, &size);
    bool legacy = false;
    if (err == ESP_OK) {
        if (size != sizeof(*record) || record->registered > 1) err = ESP_ERR_INVALID_STATE;
        else { config = record->config; registered = record->registered == 1; }
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        size = sizeof(config);
        err = nvs_get_blob(h, "config_v1", &config, &size);
        if (err == ESP_OK && size != sizeof(config)) err = ESP_ERR_INVALID_STATE;
        legacy = err == ESP_OK;
    }
    memset(record, 0, sizeof(*record)); free(record); nvs_close(h);
    bootloader_random_enable();
    if (err == ESP_ERR_NVS_NOT_FOUND) err = generate_identity();
    else if (err == ESP_OK && !identity_valid()) err = ESP_ERR_INVALID_STATE;
    else if (err == ESP_OK && legacy) err = persist(&config);
    bootloader_random_disable();
    if (err != ESP_OK) return err;
    uint8_t mac[6];
    err=esp_read_mac(mac,ESP_MAC_WIFI_STA);
    if(err!=ESP_OK)return err;
    snprintf(device_id,sizeof(device_id),"%02X%02X%02X%02X%02X%02X",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    snprintf(device_hostname,sizeof(device_hostname),"Lz12-USB-BRG-%s",device_id+6);
    pairing_mutex=xSemaphoreCreateMutex();
    if(!pairing_mutex)return ESP_ERR_NO_MEM;
    configured = !bridge_needs_setup(config.ssid, config.wifi_password, config.tailscale_key);
    setup_mode = !configured || force_setup;
    gpio_config_t pin = {.pin_bit_mask = 1ULL << GPIO_NUM_0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    err = gpio_config(&pin);
    if (err != ESP_OK) return err;
    if (!setup_mode && xTaskCreate(setup_button_task, "setup_button", 3072, NULL, 3, NULL) != pdPASS)
        return ESP_ERR_NO_MEM;
    return ESP_OK;
}
static bool authorized(httpd_req_t *req) {
    /* Setup AP (STA scan only): WPA2 is the access gate. This non-secret custom header
       prevents cross-origin browser requests; it is not a second password. */
    if (!setup_mode) return false;
    char header[16] = {0};
    return httpd_req_get_hdr_value_str(req, "X-USB-Bridge", header, sizeof(header)) == ESP_OK &&
           strcmp(header, "setup") == 0;
}
static esp_err_t denied(httpd_req_t *req) {
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Open the device setup page while connected to its hotspot");
}
static esp_err_t page_get(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; frame-ancestors 'none'");
    return httpd_resp_send(req, (const char *)setup_html, HTTPD_RESP_USE_STRLEN);
}
bool bridge_certificate_sha256(uint8_t digest[32]) {
    mbedtls_x509_crt cert; mbedtls_x509_crt_init(&cert);
    int ret = mbedtls_x509_crt_parse(&cert, (const unsigned char *)config.certificate_pem, strlen(config.certificate_pem)+1);
    if (!ret) ret = mbedtls_sha256(cert.raw.p, cert.raw.len, digest, 0);
    mbedtls_x509_crt_free(&cert);
    return ret == 0;
}
static esp_err_t send_json(httpd_req_t *req, cJSON *j) {
    if (!j) return ESP_ERR_NO_MEM;
    char *body = cJSON_PrintUnformatted(j); cJSON_Delete(j);
    if (!body) return ESP_ERR_NO_MEM;
    httpd_resp_set_type(req, "application/json"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, body); memset(body, 0, strlen(body)); free(body);
    return err;
}
static esp_err_t device_get(httpd_req_t *req) {
    if(!authorized(req))return denied(req);
    cJSON *j=cJSON_CreateObject();
    if(!j || !cJSON_AddStringToObject(j,"id",device_id) || !cJSON_AddStringToObject(j,"name",device_hostname)) {
        cJSON_Delete(j);return ESP_ERR_NO_MEM;
    }
    return send_json(req,j);
}
static esp_err_t forget_clients_post(httpd_req_t *req) {
    if (!authorized(req)) return denied(req);
    bridge_config_t *updated=malloc(sizeof(*updated));
    if (!updated) return ESP_ERR_NO_MEM;
    *updated=config;
    unsigned char bytes[32]; esp_fill_random(bytes,sizeof(bytes)); hex(bytes,sizeof(bytes),updated->token);
    memset(bytes,0,sizeof(bytes));
    esp_err_t err=persist_record(updated,registered);
    if (err==ESP_OK) config=*updated;
    memset(updated,0,sizeof(*updated)); free(updated);
    if (err!=ESP_OK) return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"清除配对失败，请重试");
    return httpd_resp_sendstr(req,"已清除旧电脑的连接凭据。重启后请在 Windows 搜索设备并按 BOOT 重新配对。");
}
static esp_err_t scan_get(httpd_req_t *req) {
    if (!authorized(req)) return denied(req);
    wifi_scan_config_t scan={.show_hidden=false,.scan_type=WIFI_SCAN_TYPE_ACTIVE,
        .scan_time={.active={.min=40,.max=120}}};
    esp_err_t err=esp_wifi_scan_start(&scan,true);
    if (err!=ESP_OK) return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"扫描失败，请稍后重试或手动输入 Wi-Fi 名称");
    uint16_t count=32;
    wifi_ap_record_t *records=calloc(count,sizeof(*records));
    if (!records) { esp_wifi_clear_ap_list(); return ESP_ERR_NO_MEM; }
    err=esp_wifi_scan_get_ap_records(&count,records); /* Frees driver's scan list, including excess records. */
    if (err!=ESP_OK) { esp_wifi_clear_ap_list(); free(records); return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"无法读取扫描结果"); }
    cJSON *root=cJSON_CreateObject(), *networks=root ? cJSON_AddArrayToObject(root,"networks") : NULL;
    if (!networks) { cJSON_Delete(root); free(records); return ESP_ERR_NO_MEM; }
    /* IDF records are ordered by descending RSSI. Keep the strongest of each SSID. */
    for (uint16_t i=0; i<count; ++i) {
        records[i].ssid[32]=0;
        if (!records[i].ssid[0] || strcmp((char *)records[i].ssid,SETUP_SSID)==0) continue;
        bool duplicate=false;
        for (uint16_t j=0; j<i; ++j) if (strcmp((char *)records[i].ssid,(char *)records[j].ssid)==0) { duplicate=true; break; }
        if (duplicate) continue;
        cJSON *item=cJSON_CreateObject();
        if (!item || !cJSON_AddStringToObject(item,"ssid",(char *)records[i].ssid) ||
            !cJSON_AddNumberToObject(item,"rssi",records[i].rssi) ||
            !cJSON_AddBoolToObject(item,"secure",records[i].authmode!=WIFI_AUTH_OPEN) ||
            !cJSON_AddItemToArray(networks,item)) {
            cJSON_Delete(item); cJSON_Delete(root); free(records); return ESP_ERR_NO_MEM;
        }
    }
    free(records); return send_json(req,root);
}
static const char *json_string(cJSON *root, const char *name) {
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}
static esp_err_t configure_post(httpd_req_t *req) {
    if (!authorized(req)) return denied(req);
    if (!req->content_len || req->content_len > 1024) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid body length");
    char body[1025]; size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) return ESP_FAIL;
        received += (size_t)n;
    }
    body[received] = 0;
    cJSON *j = cJSON_ParseWithLength(body, received + 1);
    memset(body, 0, sizeof(body));
    const char *ssid = json_string(j, "ssid"), *password = json_string(j, "wifiPassword"), *key = json_string(j, "tailscaleKey");
    if (!bridge_valid_wifi(ssid, password) || !bridge_valid_tailkey(key)) {
        cJSON_Delete(j); return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid SSID, Wi-Fi password, or Tailscale auth key");
    }
    bridge_config_t *updated = malloc(sizeof(*updated));
    if (!updated) { cJSON_Delete(j); return ESP_ERR_NO_MEM; }
    *updated = config;
    snprintf(updated->ssid, sizeof(updated->ssid), "%s", ssid);
    snprintf(updated->wifi_password, sizeof(updated->wifi_password), "%s", password);
    snprintf(updated->tailscale_key, sizeof(updated->tailscale_key), "%s", key);
    bool keep = bridge_keep_registration(registered, config.tailscale_key, updated->tailscale_key);
    esp_err_t err = persist_record(updated, keep);
    if (err == ESP_OK) { config = *updated; registered = keep; }
    memset(updated, 0, sizeof(*updated)); free(updated); cJSON_Delete(j);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Storage failed; configuration not applied");
    return httpd_resp_sendstr(req, "配置已保存。点击重启并连接，然后在 Windows 搜索设备，选择后短按 BOOT 确认。");
}
static esp_err_t restart_post(httpd_req_t *req) {
    if (!authorized(req)) return denied(req);
    esp_err_t err = httpd_resp_sendstr(req, "设备即将重启，热点会断开。请切回原 Wi-Fi。");
    if (err == ESP_OK) atomic_store(&restart_requested, true);
    return err;
}
static esp_err_t start_setup(void) {
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    if (!ap) return ESP_ERR_NO_MEM;
    wifi_config_t settings = {0};
    snprintf((char *)settings.ap.ssid, sizeof(settings.ap.ssid), "%s", SETUP_SSID);
    memcpy(settings.ap.password, SETUP_PASSWORD, strlen(SETUP_PASSWORD));
    settings.ap.authmode = WIFI_AUTH_WPA2_PSK; settings.ap.max_connection = 1; settings.ap.channel = 1;
    /* STA is used for scanning only: do not connect it during setup. */
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &settings);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err != ESP_OK) return err;
    printf("\nWi-Fi setup hotspot ready: %s\nOpen http://192.168.4.1 to configure Wi-Fi and Tailscale.\n", SETUP_SSID);
    printf("Device identifier: %s | LAN hostname: %s\n",device_id,device_hostname);
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG(); hc.max_open_sockets = 2; hc.stack_size = 8192; hc.recv_wait_timeout = 5;
    err = httpd_start(&server, &hc);
    if (err != ESP_OK) return err;
    const httpd_uri_t routes[] = {
        {.uri="/", .method=HTTP_GET, .handler=page_get},
        {.uri="/scan", .method=HTTP_GET, .handler=scan_get},
        {.uri="/device", .method=HTTP_GET, .handler=device_get},
        {.uri="/forget-clients", .method=HTTP_POST, .handler=forget_clients_post},
        {.uri="/configure", .method=HTTP_POST, .handler=configure_post},
        {.uri="/restart", .method=HTTP_POST, .handler=restart_post},
    };
    for (size_t i = 0; i < sizeof(routes)/sizeof(routes[0]); i++) {
        err = httpd_register_uri_handler(server, &routes[i]); if (err != ESP_OK) return err;
    }
    return ESP_OK;
}
static void network_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
        atomic_store(&pending_network_event, 1);
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        atomic_store(&pending_network_event, 2);
}
esp_err_t bridge_network_start(void) {
    esp_err_t err = esp_netif_init(); if (err != ESP_OK) return err;
    err = esp_event_loop_create_default(); if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init); if (err != ESP_OK) return err;
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM); if (err != ESP_OK) return err;
    if (setup_mode) return start_setup();
    if (!configured) return ESP_OK;
    station = esp_netif_create_default_wifi_sta(); if (!station) return ESP_ERR_NO_MEM;
    err=esp_netif_set_hostname(station,device_hostname); if(err!=ESP_OK)return err;
    err = esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event, NULL);
    if (err == ESP_OK) err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, network_event, NULL);
    wifi_config_t settings = {0};
    memcpy(settings.sta.ssid, config.ssid, strlen(config.ssid));
    memcpy(settings.sta.password, config.wifi_password, strlen(config.wifi_password));
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_STA, &settings);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err == ESP_OK) err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err == ESP_OK) err = esp_wifi_connect();
    next_wifi_attempt = esp_timer_get_time() + 30000000;
    return err;
}
void bridge_platform_tick(void) {
    if (setup_mode) {
        if (atomic_exchange(&restart_requested, false)) {
            vTaskDelay(pdMS_TO_TICKS(750));
            esp_restart();
        }
        return;
    }
    if (!configured) return;
    int event = atomic_exchange(&pending_network_event, 0);
    if (event == 1) {
        wifi_up = false; tail_ip[0] = 0;
        next_wifi_attempt = esp_timer_get_time() + wifi_backoff * 1000000LL;
        if (wifi_backoff < 32) wifi_backoff *= 2;
    } else if (event == 2) {
        wifi_up = true; wifi_backoff = 1; needs_rebind = tail_started;
        if (config.tailscale_key[0]) {
            if (!sntp_started) {
                esp_sntp_config_t clock_config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
                clock_config.wait_for_sync = false;
                sntp_started = esp_netif_sntp_init(&clock_config) == ESP_OK;
                if (!sntp_started) ESP_LOGE(TAG, "SNTP initialization failed; Tailnet waits for clock");
            } else esp_netif_sntp_start();
        }
        esp_netif_ip_info_t ip;
        if (esp_netif_get_ip_info(station, &ip) == ESP_OK)
            printf("LAN address: " IPSTR " | hostname: %s | device: %s\n", IP2STR(&ip.ip),device_hostname,device_id);
    }
    if (!wifi_up) {
        if (esp_timer_get_time() >= next_wifi_attempt) {
            esp_wifi_connect(); next_wifi_attempt = esp_timer_get_time() + 30000000;
        }
        return;
    }
    if (!config.tailscale_key[0]) return;
    /* Do not weaken DERP certificate validity checks while the clock is unset.
     * LAN TLS uses the pinned device identity and stays available independently. */
    time_t now = time(NULL);
    if (now < (time_t)1704067200 || now >= (time_t)4102444800LL) {
        if (esp_timer_get_time() >= next_clock_notice) {
            ESP_LOGW(TAG, "Waiting for SNTP clock before Tailnet TLS; LAN remains available");
            next_clock_notice = esp_timer_get_time() + 30000000;
        }
        return;
    }
    if ((!tail || !tail_started) && esp_timer_get_time() < next_tail_attempt) return;
    if (!tail) {
        next_tail_attempt = esp_timer_get_time() + 30000000;
        microlink_config_t settings = {.auth_key=bridge_registration_authkey(config.tailscale_key, registered), .registration_cb=registration_succeeded, .device_name="usb-bridge", .enable_derp=true,
            .enable_stun=true, .enable_disco=true, .max_peers=8, .advertise_exit_node=false, .peerapi_port=0};
        tail = microlink_init(&settings);
        if (!tail) { ESP_LOGE(TAG, "Tailnet initialization failed"); return; }
    }
    if (!tail_started) {
        next_tail_attempt = esp_timer_get_time() + 30000000;
        if (microlink_start(tail) == ESP_OK) tail_started = true;
        return;
    }
    if (needs_rebind) { microlink_rebind(tail); needs_rebind = false; }
    microlink_state_t state = microlink_get_state(tail);
    if (state != last_tail_state) {
        ESP_LOGI(TAG, "Tailnet state: %d", (int)state);
        if (state == ML_STATE_ERROR) ESP_LOGE(TAG, "Tailnet authorization failed; physically enter setup to update auth key");
        last_tail_state = state;
    }
    if (microlink_is_connected(tail)) {
        char current[16]; microlink_ip_to_str(microlink_get_vpn_ip(tail), current);
        if (strcmp(current, tail_ip)) { memcpy(tail_ip, current, sizeof(tail_ip)); printf("Tailnet address: %s\n", tail_ip); }
    } else tail_ip[0] = 0;
    /* MicroLink reconnects transport itself and retains NVS machine/node keys.
       ML_STATE_ERROR requires operator reauthorization; never factory-reset it. */
}
