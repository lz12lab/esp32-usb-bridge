#include "discovery_protocol.h"
#include <stdio.h>
#include <string.h>
bool bridge_discovery_query_valid(const uint8_t *data,size_t n,uint32_t sender,uint32_t local,uint32_t mask) {
    return data && n==20 && !memcmp(data,"UBD1",4) && local && mask && sender &&
           (sender&mask)==(local&mask) && (sender&~mask)!=0 && (sender|mask)!=UINT32_MAX;
}
bool bridge_discovery_allow(bridge_discovery_rate_t *r,uint32_t now) {
    if((uint32_t)(now-r->window)>=1000){r->window=now;r->count=0;}
    if(r->count>=10)return false;
    ++r->count;return true;
}
int bridge_discovery_format(char *out,size_t cap,const uint8_t nonce[16],const char *id,const char *name,const char *state) {
    char text[33];static const char hex[]="0123456789abcdef";
    for(unsigned i=0;i<16;i++){text[2*i]=hex[nonce[i]>>4];text[2*i+1]=hex[nonce[i]&15];}text[32]=0;
    /* id/name/state are fixed-format firmware-owned identifiers, never request data. */
    int n=snprintf(out,cap,"{\"protocol\":\"LZ12-USB-BRIDGE/1\",\"nonce\":\"%s\",\"id\":\"%s\",\"name\":\"%s\",\"port\":3241,\"state\":\"%s\"}",text,id,name,state);
    return n>=0 && (size_t)n<cap ? n : -1;
}
