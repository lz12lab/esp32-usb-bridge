#include "tunnel_auth.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
 const char *token="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
 uint8_t p[69]={0}; memcpy(p,"UBR1",4); memcpy(p+4,token,64);
 assert(bridge_auth_valid(p,68,token));
 for(size_t n=0;n<68;n++) assert(!bridge_auth_valid(p,n,token));
 assert(!bridge_auth_valid(p,69,token));
 for(size_t i=0;i<68;i++){ p[i]^=1; assert(!bridge_auth_valid(p,68,token)); p[i]^=1; }
 assert(!bridge_auth_valid(p,68,""));
 assert(!bridge_auth_valid(NULL,68,token));
 assert(!bridge_auth_valid(p,68,NULL));
 memset(p+4,'Z',64); char bad[65]; memset(bad,'Z',64); bad[64]=0;
 assert(!bridge_auth_valid(p,68,bad));
 puts("tunnel auth: valid, truncation, excess, all-byte corruption, malformed secrets passed");
}
