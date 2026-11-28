#include <assert.h>
#include <string.h>
#include <stdint.h>
#include "discovery_protocol.h"
int main(void){
 unsigned char query[21]="UBD1";for(int i=0;i<16;i++)query[4+i]=(uint8_t)i;
 assert(bridge_discovery_query_valid(query,20,0xc0a80102,0xc0a80103,0xffffff00));
 assert(!bridge_discovery_query_valid(query,19,0xc0a80102,0xc0a80103,0xffffff00));
 assert(!bridge_discovery_query_valid(query,21,0xc0a80102,0xc0a80103,0xffffff00));
 assert(!bridge_discovery_query_valid(query,20,0x64400002,0xc0a80103,0xffffff00));
 assert(!bridge_discovery_query_valid(query,20,0xc0a801ff,0xc0a80103,0xffffff00));
 assert(!bridge_discovery_query_valid(query,20,0xc0a80100,0xc0a80103,0xffffff00));
 assert(!bridge_discovery_query_valid(query,20,0,0,0));
 char output[512];int n=bridge_discovery_format(output,sizeof(output),query+4,"020000000001","Lz12-USB-BRG-000001","ready");
 assert(n>0 && strstr(output,"\"nonce\":\"000102030405060708090a0b0c0d0e0f\""));
 assert(strstr(output,"\"id\":\"020000000001\"") && strstr(output,"\"port\":3241"));
 assert(bridge_discovery_format(output,10,query+4,"020000000001","name","ready")<0);
 bridge_discovery_rate_t rate={0};for(int i=0;i<10;i++)assert(bridge_discovery_allow(&rate,10));
 assert(!bridge_discovery_allow(&rate,999));assert(bridge_discovery_allow(&rate,1000));
 rate=(bridge_discovery_rate_t){.window=UINT32_MAX-500,.count=10};assert(!bridge_discovery_allow(&rate,498));assert(bridge_discovery_allow(&rate,499));
 return 0;
}
