#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t window; unsigned count; } bridge_discovery_rate_t;
bool bridge_discovery_query_valid(const uint8_t *data,size_t length,uint32_t sender,uint32_t local,uint32_t mask);
bool bridge_discovery_allow(bridge_discovery_rate_t *rate,uint32_t now);
int bridge_discovery_format(char *output,size_t capacity,const uint8_t nonce[16],const char *id,const char *name,const char *state);
