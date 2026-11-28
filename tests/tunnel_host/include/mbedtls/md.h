#pragma once
#include <openssl/hmac.h>
typedef EVP_MD mbedtls_md_info_t;
#define MBEDTLS_MD_SHA256 1
static inline const mbedtls_md_info_t *mbedtls_md_info_from_type(int type) { (void)type; return EVP_sha256(); }
static inline int mbedtls_md_hmac(const mbedtls_md_info_t *md,const unsigned char *key,size_t kn,const unsigned char *data,size_t n,unsigned char *out) {
    unsigned len=0; return HMAC(md,key,(int)kn,data,n,out,&len) && len==32 ? 0 : -1;
}
