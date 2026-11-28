#pragma once
#include <stddef.h>
typedef struct esp_tls esp_tls_t;
typedef struct {
 const unsigned char *servercert_buf, *serverkey_buf;
 size_t servercert_bytes, serverkey_bytes;
 int tls_handshake_timeout_ms;
} esp_tls_cfg_server_t;
#define ESP_TLS_ERR_SSL_WANT_READ -0x6900
#define ESP_TLS_ERR_SSL_WANT_WRITE -0x6880
esp_tls_t *esp_tls_init(void);
int esp_tls_server_session_create(const esp_tls_cfg_server_t *, int, esp_tls_t *);
void esp_tls_server_session_delete(esp_tls_t *);
int esp_tls_conn_read(esp_tls_t *, void *, size_t);
int esp_tls_conn_write(esp_tls_t *, const void *, size_t);
