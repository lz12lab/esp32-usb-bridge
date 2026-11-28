#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "pairing_gate.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    char ssid[33];
    char wifi_password[65];
    char tailscale_key[256];
    char token[65];
    char certificate_pem[2048];
    char private_key_pem[2048];
} bridge_config_t;
const bridge_config_t *bridge_config(void);
bool bridge_certificate_sha256(uint8_t digest[32]);
uint32_t bridge_pair_begin(void);
bridge_pair_status_t bridge_pair_poll(uint32_t owner);
void bridge_pair_end(uint32_t owner);
bool bridge_pair_pending(void);
const char *bridge_device_id(void);
const char *bridge_hostname(void);
bool bridge_lan_subnet(uint32_t *address, uint32_t *netmask);
esp_err_t bridge_platform_init(void);
esp_err_t bridge_network_start(void);
void bridge_platform_tick(void);
bool bridge_is_configured(void);
const char *bridge_tailnet_ip(void);
#ifdef __cplusplus
}
#endif
