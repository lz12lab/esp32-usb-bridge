/* Host boundaries only. The tunnel and authentication compile unmodified. */
#include "esp_tls.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "bridge_platform.h"
#include "bridge_tunnel.h"
#include "bridge_discovery.h"
#include "pairing_gate.h"
#include <arpa/inet.h>
#include <stdatomic.h>
#include <openssl/ssl.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include <inttypes.h>

void host_tunnel_local_mode(int mode);
bool host_tunnel_hold_stats(void);
void host_tunnel_release_stats(void);
static atomic_int tls_write_mode;
struct esp_tls { SSL_CTX *ctx; SSL *ssl; unsigned want_write, test_writes; bool test_blocked; };
esp_tls_t *esp_tls_init(void) { return calloc(1, sizeof(esp_tls_t)); }
int esp_tls_server_session_create(const esp_tls_cfg_server_t *cfg, int fd, esp_tls_t *t) {
    int no_delay = -1;
    socklen_t option_size = sizeof(no_delay);
    if (getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, &option_size) != 0) {
        perror("accepted TLS socket TCP_NODELAY");
        return -1;
    }
    printf("TLS_NODELAY=%d\n", !!no_delay); fflush(stdout);
    t->ctx = SSL_CTX_new(TLS_server_method());
    if (!t->ctx) return -1;
    BIO *cert_bio = BIO_new_mem_buf(cfg->servercert_buf, (int)cfg->servercert_bytes);
    BIO *key_bio = BIO_new_mem_buf(cfg->serverkey_buf, (int)cfg->serverkey_bytes);
    X509 *cert = PEM_read_bio_X509(cert_bio, NULL, NULL, NULL);
    EVP_PKEY *key = PEM_read_bio_PrivateKey(key_bio, NULL, NULL, NULL);
    int good = cert && key && SSL_CTX_use_certificate(t->ctx, cert) == 1 &&
        SSL_CTX_use_PrivateKey(t->ctx, key) == 1;
    X509_free(cert); EVP_PKEY_free(key); BIO_free(cert_bio); BIO_free(key_bio);
    if (!good) return -1;
    t->ssl = SSL_new(t->ctx);
    if (!t->ssl || SSL_set_fd(t->ssl, fd) != 1) return -1;
    /* Small send queues make backpressure exercise WANT_WRITE, not just RAM. */
    int size = 8192;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
    return SSL_accept(t->ssl) == 1 ? 0 : -1;
}
static int result(esp_tls_t *t, int n) {
    if (n > 0) return n;
    switch (SSL_get_error(t->ssl, n)) {
    case SSL_ERROR_WANT_READ: return ESP_TLS_ERR_SSL_WANT_READ;
    case SSL_ERROR_WANT_WRITE: ++t->want_write; return ESP_TLS_ERR_SSL_WANT_WRITE;
    case SSL_ERROR_ZERO_RETURN: return 0;
    default: return -1;
    }
}
int esp_tls_conn_read(esp_tls_t *t, void *p, size_t n) { return result(t, SSL_read(t->ssl, p, (int)n)); }
int esp_tls_conn_write(esp_tls_t *t, const void *p, size_t n) {
    const int mode = atomic_load(&tls_write_mode);
    if (mode == 2 || (mode == 1 && !(t->test_writes++ & 1))) {
        if (mode == 2 && !t->test_blocked) { t->test_blocked = true; puts("TLS_TEST_BLOCKED"); fflush(stdout); }
        ++t->want_write; return ESP_TLS_ERR_SSL_WANT_WRITE;
    }
    if (mode == 1 && n > 3) n = 3;
    return result(t, SSL_write(t->ssl, p, (int)n));
}
void esp_tls_server_session_delete(esp_tls_t *t) {
    printf("TLS_WANT_WRITE=%u\n", t->want_write); fflush(stdout);
    SSL_free(t->ssl); SSL_CTX_free(t->ctx); free(t);
}
static atomic_int_fast64_t clock_offset_ms;
int64_t esp_timer_get_time(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000 + atomic_load(&clock_offset_ms)*1000;
}
struct host_semaphore { pthread_mutex_t mutex; unsigned count, max; };
SemaphoreHandle_t xSemaphoreCreateCounting(unsigned max, unsigned initial) {
    SemaphoreHandle_t s = calloc(1, sizeof(*s));
    if (s) { pthread_mutex_init(&s->mutex, NULL); s->count = initial; s->max = max; }
    return s;
}
int xSemaphoreTake(SemaphoreHandle_t s, unsigned ticks) {
    (void)ticks; pthread_mutex_lock(&s->mutex);
    int ok = s->count > 0; if (ok) --s->count;
    pthread_mutex_unlock(&s->mutex); return ok;
}
int xSemaphoreGive(SemaphoreHandle_t s) {
    pthread_mutex_lock(&s->mutex);
    int ok = s->count < s->max; if (ok) ++s->count;
    pthread_mutex_unlock(&s->mutex); return ok;
}
void vSemaphoreDelete(SemaphoreHandle_t s) { pthread_mutex_destroy(&s->mutex); free(s); }
struct task { void (*fn)(void *); void *arg; };
static void *run_task(void *arg) {
    struct task task = *(struct task *)arg; free(arg); task.fn(task.arg); return NULL;
}
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *arg, unsigned priority, void *handle) {
    (void)name; (void)stack; (void)priority; (void)handle;
    struct task *task = malloc(sizeof(*task)); if (!task) return 0;
    *task = (struct task){fn, arg}; pthread_t thread;
    if (pthread_create(&thread, NULL, run_task, task)) { free(task); return 0; }
    pthread_detach(thread); return 1;
}
void vTaskDelete(void *task) { (void)task; pthread_exit(NULL); }
void vTaskDelay(unsigned ms) { usleep(ms * 1000); }
static bridge_config_t settings;
const bridge_config_t *bridge_config(void) { return &settings; }
bool bridge_is_configured(void) { return true; }
void esp_fill_random(void *out, size_t size) { if (RAND_bytes(out,(int)size)!=1) abort(); }
bool bridge_certificate_sha256(uint8_t digest[32]) {
    BIO *bio=BIO_new_mem_buf(settings.certificate_pem,-1);
    X509 *cert=PEM_read_bio_X509(bio,NULL,NULL,NULL);
    unsigned n=0; bool ok=cert && X509_digest(cert,EVP_sha256(),digest,&n)==1 && n==32;
    X509_free(cert); BIO_free(bio); return ok;
}
static bridge_pair_gate_t gate;
static pthread_mutex_t gate_mutex=PTHREAD_MUTEX_INITIALIZER;
static uint32_t now_ms(void){return (uint32_t)(esp_timer_get_time()/1000);}
uint32_t bridge_pair_begin(void){pthread_mutex_lock(&gate_mutex);uint32_t id=bridge_gate_begin(&gate,now_ms());pthread_mutex_unlock(&gate_mutex);if(id){puts("PAIR_PENDING");fflush(stdout);}return id;}
bridge_pair_status_t bridge_pair_poll(uint32_t id){pthread_mutex_lock(&gate_mutex);bridge_pair_status_t s=bridge_gate_poll(&gate,id,now_ms());pthread_mutex_unlock(&gate_mutex);return s;}
void bridge_pair_end(uint32_t id){pthread_mutex_lock(&gate_mutex);bridge_gate_end(&gate,id);pthread_mutex_unlock(&gate_mutex);}
bool bridge_pair_pending(void){pthread_mutex_lock(&gate_mutex);bool b=bridge_gate_current(&gate,now_ms())!=0;pthread_mutex_unlock(&gate_mutex);return b;}
const char *bridge_device_id(void){return "020000000001";}
const char *bridge_hostname(void){return "Lz12-USB-BRG-000001";}
bool bridge_lan_subnet(uint32_t *ip,uint32_t *mask){*ip=htonl(0x7f000001);*mask=htonl(0xff000000);return true;}
static void read_pem(const char *path, char *dest, size_t capacity) {
    FILE *file = fopen(path, "rb"); if (!file) { perror(path); exit(2); }
    size_t n = fread(dest, 1, capacity - 1, file);
    if (!feof(file)) { fprintf(stderr, "PEM exceeds configuration capacity\n"); exit(2); }
    dest[n] = 0; fclose(file);
}
static void print_latency(const char *name, const bridge_tunnel_latency_stats_t *s) {
    printf("\"%s\":{\"count\":%" PRIu64 ",\"total_us\":%" PRIu64 ",\"max_us\":%" PRIu64
           ",\"errors\":%" PRIu64 ",\"bytes\":%" PRIu64 ",\"write_retry\":%" PRIu64 ",\"lost\":%" PRIu64 "}",
           name,s->count,s->total_us,s->max_us,s->errors,s->bytes,s->write_retry,s->lost);
}
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    signal(SIGPIPE, SIG_IGN);
    read_pem(argv[1], settings.certificate_pem, sizeof(settings.certificate_pem));
    read_pem(argv[2], settings.private_key_pem, sizeof(settings.private_key_pem));
    strcpy(settings.token, "fedcba9876543210fedcba98765432100123456789abcdef0123456789abcdef");
    if (bridge_tunnel_start() != ESP_OK) return 1;
    if(bridge_discovery_start()!=ESP_OK)return 1;
    puts("READY"); fflush(stdout);
    char command[32];
    while(fgets(command,sizeof(command),stdin)) {
        if(!strcmp(command,"SHORT\n")) {
            pthread_mutex_lock(&gate_mutex);
            bridge_gate_confirm(&gate,bridge_gate_current(&gate,now_ms()),now_ms());
            pthread_mutex_unlock(&gate_mutex);
            puts("BUTTON_ACK");fflush(stdout);
        } else if(!strcmp(command,"ADVANCE\n"))atomic_fetch_add(&clock_offset_ms,61000);
        else if(!strcmp(command,"STATS\n")) {
            bridge_tunnel_diagnostics_t stats;
            if(!bridge_tunnel_take_diagnostics(&stats)) puts("STATS=busy");
            else { printf("STATS={"); print_latency("tls_to_local",&stats.tls_to_local); printf(",");
                print_latency("local_to_tls",&stats.local_to_tls); puts("}"); }
            fflush(stdout);
        }
        else if(!strcmp(command,"PARTIAL\n")) {
            host_tunnel_local_mode(1); atomic_store(&tls_write_mode,1); puts("MODE_ACK"); fflush(stdout);
        }
        else if(!strcmp(command,"BLOCK_TLS\n")) {
            atomic_store(&tls_write_mode,2); puts("MODE_ACK"); fflush(stdout);
        }
        else if(!strcmp(command,"BLOCK_LOCAL\n")) {
            host_tunnel_local_mode(2); puts("MODE_ACK"); fflush(stdout);
        }
        else if(!strcmp(command,"HOLD_STATS\n")) {
            puts(host_tunnel_hold_stats() ? "STATS_LOCKED" : "STATS_LOCK_FAILED"); fflush(stdout);
        }
        else if(!strcmp(command,"RELEASE_STATS\n")) {
            host_tunnel_release_stats(); puts("STATS_UNLOCKED"); fflush(stdout);
        }
    }
    for (;;) pause();
}
