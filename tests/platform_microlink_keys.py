"""Exercise actual vendored identity persistence code with an in-memory NVS backend."""
import pathlib, subprocess, tempfile
root = pathlib.Path(__file__).resolve().parents[1]
source = (root / 'firmware/components/microlink/src/microlink.c').read_text()
start = source.index('static void generate_keypair(')
end = source.index('/* ============================================================================\n * cJSON', start)
prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdbool.h>
#include <stdlib.h>
typedef int esp_err_t;
typedef int nvs_handle_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NVS_NOT_FOUND 1
#define ESP_ERR_INVALID_SIZE 2
#define ESP_ERR_INVALID_STATE 3
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define NVS_READWRITE 0
#define NVS_NAMESPACE "microlink"
#define NVS_KEY_MACHINE_PRI "machine_pri"
#define NVS_KEY_MACHINE_PUB "machine_pub"
#define NVS_KEY_WG_PRI "wg_private"
#define NVS_KEY_WG_PUB "wg_public"
#define NVS_KEY_DISCO_PRI "disco_pri"
#define NVS_KEY_DISCO_PUB "disco_pub"
typedef struct { uint8_t machine_private_key[32], machine_public_key[32], wg_private_key[32], wg_public_key[32], disco_private_key[32], disco_public_key[32]; } microlink_t;
static int open_error, write_error, commit_error, read_error, writes, partial_legacy;
static unsigned char saved[192]; static size_t saved_len;
static int nvs_open(const char *s,int mode,nvs_handle_t *h) {(void)s;(void)mode;*h=1;return open_error;}
static void nvs_close(nvs_handle_t h) {(void)h;}
static int nvs_get_blob(nvs_handle_t h,const char *name,void *out,size_t *n) {
 (void)h; if(read_error) return read_error;
 if(!strcmp(name,"keys_v1") && saved_len) {if(*n<saved_len)return ESP_ERR_INVALID_SIZE;memcpy(out,saved,saved_len);*n=saved_len;return ESP_OK;}
 if(partial_legacy && !strcmp(name,NVS_KEY_MACHINE_PRI)){memset(out,2,32);*n=32;return ESP_OK;}
 return ESP_ERR_NVS_NOT_FOUND;
}
static int nvs_set_blob(nvs_handle_t h,const char *name,const void *data,size_t n) {(void)h;(void)name;writes++;if(write_error)return write_error;assert(n<=sizeof saved);memcpy(saved,data,n);saved_len=n;return ESP_OK;}
static int nvs_commit(nvs_handle_t h) {(void)h;return commit_error;}
static void esp_fill_random(void *out,size_t n) {memset(out,0x5a,n);}
static void x25519_base(uint8_t *pub,const uint8_t *pri,int count) {(void)count;for(int i=0;i<32;i++)pub[i]=pri[i]^0x77;}
static void reset(void) {open_error=write_error=commit_error=read_error=writes=partial_legacy=0;saved_len=0;}
'''
suffix = r'''
int main(void) {
 microlink_t ml={0}, again={0};
 reset();open_error=99;assert(load_or_generate_keys(&ml)==99);assert(!writes);
 reset();write_error=88;assert(load_or_generate_keys(&ml)==88);
 reset();commit_error=77;assert(load_or_generate_keys(&ml)==77);
 reset();read_error=66;assert(load_or_generate_keys(&ml)==66);assert(!writes);
 reset();partial_legacy=1;assert(load_or_generate_keys(&ml)!=ESP_OK);assert(!writes);
 reset();assert(load_or_generate_keys(&ml)==ESP_OK);assert(writes==1);
 assert(load_or_generate_keys(&again)==ESP_OK);assert(!memcmp(&ml,&again,sizeof ml));assert(writes==1);
 saved_len=31;assert(load_or_generate_keys(&again)!=ESP_OK);assert(writes==1);
 reset();assert(load_or_generate_keys(&ml)==ESP_OK);saved[32]^=1;assert(load_or_generate_keys(&again)!=ESP_OK);
 return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    test = pathlib.Path(tmp)/'keys.c'; test.write_text(prefix+source[start:end]+suffix)
    exe = pathlib.Path(tmp)/'keys'
    subprocess.run(['cc','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',str(test),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print('MicroLink NVS failure and identity persistence tests passed')
