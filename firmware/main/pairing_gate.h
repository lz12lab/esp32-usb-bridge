#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef enum { BRIDGE_PAIR_WAIT, BRIDGE_PAIR_APPROVED, BRIDGE_PAIR_EXPIRED } bridge_pair_status_t;
typedef struct { uint32_t sequence, owner, started; bool approved; } bridge_pair_gate_t;
/* Caller serializes access. None of these functions perform I/O. */
uint32_t bridge_gate_begin(bridge_pair_gate_t *gate,uint32_t now_ms);
uint32_t bridge_gate_current(bridge_pair_gate_t *gate,uint32_t now_ms);
bridge_pair_status_t bridge_gate_poll(bridge_pair_gate_t *gate,uint32_t owner,uint32_t now_ms);
void bridge_gate_confirm(bridge_pair_gate_t *gate,uint32_t owner,uint32_t now_ms);
void bridge_gate_end(bridge_pair_gate_t *gate,uint32_t owner);
