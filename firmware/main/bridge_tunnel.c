#include "bridge_tunnel.h"
#include "bridge_platform.h"
#include "tunnel_auth.h"
#include "tunnel_latency.h"
#include <stdatomic.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include "esp_tls.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"

#define TUNNEL_PORT 3241
#define USBIP_PORT 3240
#define BUFFER_SIZE 4096
static SemaphoreHandle_t slots, usb_slots;
static atomic_uint active_usb;
static tunnel_latency_accumulator_t latency = TUNNEL_LATENCY_INITIALIZER;
bool bridge_tunnel_take_diagnostics(bridge_tunnel_diagnostics_t *out) { return tunnel_latency_take(&latency, out); }
const char *bridge_tunnel_state(void) { return bridge_pair_pending() ? "pairing" : atomic_load(&active_usb) ? "connected" : "ready"; }
static bool started;
static const char *TAG = "bridge_tls";
static bool again(int n) { return n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE; }
static bool socket_again(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static bool tls_exact(esp_tls_t *tls, void *buffer, size_t length, bool write_data) {
    size_t offset = 0;
    int64_t deadline = now_ms() + 5000;
    while (offset < length && now_ms() < deadline) {
        int n = write_data ? esp_tls_conn_write(tls, (char *)buffer + offset, length - offset)
                           : esp_tls_conn_read(tls, (char *)buffer + offset, length - offset);
        if (n > 0) offset += (size_t)n;
        else if (!again(n)) return false;
        else vTaskDelay(pdMS_TO_TICKS(2));
    }
    return offset == length;
}
static void keepalive(int fd) {
    int on=1, idle=15, interval=5, count=3;
    setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&on,sizeof(on));
    setsockopt(fd,SOL_SOCKET,SO_KEEPALIVE,&on,sizeof(on));
    setsockopt(fd,IPPROTO_TCP,TCP_KEEPIDLE,&idle,sizeof(idle));
    setsockopt(fd,IPPROTO_TCP,TCP_KEEPINTVL,&interval,sizeof(interval));
    setsockopt(fd,IPPROTO_TCP,TCP_KEEPCNT,&count,sizeof(count));
}
static void serve_client(void *arg) {
    int fd=(int)(intptr_t)arg, local=-1;
    uint32_t pending=0;
    bool usb_owned=false;
    tunnel_latency_token_t usb_latency={0}, tls_latency={0};
    esp_tls_t *tls=esp_tls_init();
    unsigned char *buffers=NULL;
    const bridge_config_t *settings=bridge_config();
    if (!tls) goto done;
    esp_tls_cfg_server_t config={
        .servercert_buf=(const unsigned char *)settings->certificate_pem,
        .servercert_bytes=strlen(settings->certificate_pem)+1,
        .serverkey_buf=(const unsigned char *)settings->private_key_pem,
        .serverkey_bytes=strlen(settings->private_key_pem)+1,
        .tls_handshake_timeout_ms=10000,
    };
    struct timeval timeout={.tv_sec=10};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
    keepalive(fd);
    if (esp_tls_server_session_create(&config,fd,tls)!=0) goto done;
    if (fcntl(fd,F_SETFL,fcntl(fd,F_GETFL,0)|O_NONBLOCK)<0) goto done;
    unsigned char preamble[68] = {0};
    if (!tls_exact(tls,preamble,4,false)) goto done;
    if (memcmp(preamble,"UBP2",4)==0) {
        uint8_t nonce[32];
        if(!tls_exact(tls,nonce,32,false))goto done;
        pending=bridge_pair_begin();
        if(!pending){tls_exact(tls,"BUSY",4,true);goto done;}
        if(!tls_exact(tls,"WAIT",4,true) || !tls_exact(tls,nonce,32,true))goto done;
        for(;;) {
            /* Cancellation or unexpected extra data closes only this request. */
            uint8_t extra;
            int read=esp_tls_conn_read(tls,&extra,1);
            if(!again(read))goto done;
            bridge_pair_status_t state=bridge_pair_poll(pending);
            if(state==BRIDGE_PAIR_EXPIRED){tls_exact(tls,"TIME",4,true);goto done;}
            if(state==BRIDGE_PAIR_APPROVED) {
                pending=0;
                if(tls_exact(tls,"OKAY",4,true))tls_exact(tls,(void *)settings->token,64,true);
                goto done;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    if(memcmp(preamble,"UBR1",4)!=0){tls_exact(tls,"FAIL",4,true);goto done;}
    bool authenticated=tls_exact(tls,preamble+4,64,false) &&
                       bridge_auth_valid(preamble,sizeof(preamble),settings->token);
    memset(preamble,0,sizeof(preamble));
    if (!authenticated) { tls_exact(tls,"FAIL",4,true); goto done; }
    if(xSemaphoreTake(usb_slots,0)!=pdTRUE){tls_exact(tls,"BUSY",4,true);goto done;}
    usb_owned=true;atomic_fetch_add(&active_usb,1);
    local=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(local<0) { tls_exact(tls,"BUSY",4,true); goto done; }
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(USBIP_PORT)};
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(connect(local,(struct sockaddr *)&addr,sizeof(addr))<0) { tls_exact(tls,"BUSY",4,true); goto done; }
    buffers=malloc(BUFFER_SIZE*2);
    if(!buffers) { tls_exact(tls,"BUSY",4,true); goto done; }
    if(fcntl(local,F_SETFL,fcntl(local,F_GETFL,0)|O_NONBLOCK)<0) goto done;
    if(!tls_exact(tls,"OKAY",4,true)) goto done;
    // A single task owns the TLS context. Two bounded pending buffers preserve
    // write arguments across WANT_READ/WANT_WRITE and apply backpressure.
    size_t to_usb=0, usb_offset=0, to_tls=0, tls_offset=0;
    int64_t usb_blocked_since=0, tls_blocked_since=0;
    for (;;) {
        if(!to_usb) {
            int n=esp_tls_conn_read(tls,buffers,BUFFER_SIZE);
            if(n>0) {
                tunnel_latency_begin(&usb_latency,esp_timer_get_time());
                to_usb=(size_t)n; usb_offset=0; usb_blocked_since=now_ms();
            }
            else if(!again(n)) break;
        }
        if(to_usb) {
            int n=send(local,buffers+usb_offset,to_usb,0);
            if(n>0) {
                usb_offset+=(size_t)n; to_usb-=(size_t)n; usb_blocked_since=now_ms();
                tunnel_latency_accept(&usb_latency,(size_t)n);
                if(!to_usb) tunnel_latency_finish(&latency,TUNNEL_TLS_TO_LOCAL,&usb_latency,esp_timer_get_time(),false);
                else tunnel_latency_retry(&usb_latency);
            }
            else if(n==0 || !socket_again()) break;
            else tunnel_latency_retry(&usb_latency);
        }
        if(!to_tls) {
            int n=recv(local,buffers+BUFFER_SIZE,BUFFER_SIZE,0);
            if(n>0) {
                tunnel_latency_begin(&tls_latency,esp_timer_get_time());
                to_tls=(size_t)n; tls_offset=0; tls_blocked_since=now_ms();
            }
            else if(n==0 || !socket_again()) break;
        }
        if(to_tls) {
            int n=esp_tls_conn_write(tls,buffers+BUFFER_SIZE+tls_offset,to_tls);
            if(n>0) {
                tls_offset+=(size_t)n; to_tls-=(size_t)n; tls_blocked_since=now_ms();
                tunnel_latency_accept(&tls_latency,(size_t)n);
                if(!to_tls) tunnel_latency_finish(&latency,TUNNEL_LOCAL_TO_TLS,&tls_latency,esp_timer_get_time(),false);
                else tunnel_latency_retry(&tls_latency);
            }
            else if(!again(n)) break;
            else tunnel_latency_retry(&tls_latency);
        }
        // Idle HID/CCID connections may be quiet indefinitely; time out only
        // a stalled pending write, never an idle but healthy USB device.
        if((to_usb && now_ms()-usb_blocked_since>30000) ||
           (to_tls && now_ms()-tls_blocked_since>30000)) break;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
done:
    if(usb_latency.active) tunnel_latency_finish(&latency,TUNNEL_TLS_TO_LOCAL,&usb_latency,esp_timer_get_time(),true);
    if(tls_latency.active) tunnel_latency_finish(&latency,TUNNEL_LOCAL_TO_TLS,&tls_latency,esp_timer_get_time(),true);
    if(pending)bridge_pair_end(pending);
    if(local>=0) { shutdown(local,SHUT_RDWR); close(local); }
    free(buffers);
    // esp_tls_server_session_delete frees TLS state but not accepted socket.
    if(tls) esp_tls_server_session_delete(tls);
    shutdown(fd,SHUT_RDWR); close(fd);
    if(usb_owned){atomic_fetch_sub(&active_usb,1);xSemaphoreGive(usb_slots);}
    xSemaphoreGive(slots);
    vTaskDelete(NULL);
}
static void accept_clients(void *arg) {
    int server=(int)(intptr_t)arg;
    for (;;) {
        int client=accept(server,NULL,NULL);
        if(client<0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        if(xSemaphoreTake(slots,0)!=pdTRUE) { close(client); continue; }
        if(xTaskCreate(serve_client,"usb_tls",8192,(void *)(intptr_t)client,5,NULL)!=pdPASS) {
            close(client); xSemaphoreGive(slots);
        }
    }
}
esp_err_t bridge_tunnel_start(void) {
    if(started) return ESP_ERR_INVALID_STATE;
    if(!bridge_is_configured()) return ESP_ERR_INVALID_STATE;
    slots=xSemaphoreCreateCounting(3,3);
    if(!slots) return ESP_ERR_NO_MEM;
    usb_slots=xSemaphoreCreateCounting(2,2);
    if(!usb_slots){vSemaphoreDelete(slots);slots=NULL;return ESP_ERR_NO_MEM;}
    int fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP), yes=1;
    if(fd<0) goto error;
    setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(TUNNEL_PORT),.sin_addr={.s_addr=INADDR_ANY}};
    if(bind(fd,(struct sockaddr *)&addr,sizeof(addr))<0 || listen(fd,3)<0) goto error;
    if(xTaskCreate(accept_clients,"usb_accept",4096,(void *)(intptr_t)fd,4,NULL)!=pdPASS) goto error;
    started=true;
    ESP_LOGI(TAG,"Authenticated USB tunnel listening on port %d",TUNNEL_PORT);
    return ESP_OK;
error:
    if(fd>=0) close(fd);
    vSemaphoreDelete(slots); slots=NULL;
    vSemaphoreDelete(usb_slots); usb_slots=NULL;
    return ESP_FAIL;
}
