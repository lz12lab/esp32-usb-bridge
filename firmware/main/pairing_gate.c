#include "pairing_gate.h"
uint32_t bridge_gate_current(bridge_pair_gate_t *g,uint32_t now) {
    if(g->owner && (uint32_t)(now-g->started)>=60000) { g->owner=0; g->approved=false; }
    return g->owner;
}
uint32_t bridge_gate_begin(bridge_pair_gate_t *g,uint32_t now) {
    if(bridge_gate_current(g,now))return 0;
    if(++g->sequence==0)++g->sequence;
    g->owner=g->sequence;g->started=now;g->approved=false;
    return g->owner;
}
bridge_pair_status_t bridge_gate_poll(bridge_pair_gate_t *g,uint32_t owner,uint32_t now) {
    if(!owner || bridge_gate_current(g,now)!=owner)return BRIDGE_PAIR_EXPIRED;
    if(!g->approved)return BRIDGE_PAIR_WAIT;
    g->owner=0;g->approved=false;
    return BRIDGE_PAIR_APPROVED;
}
void bridge_gate_confirm(bridge_pair_gate_t *g,uint32_t owner,uint32_t now) {
    if(owner && bridge_gate_current(g,now)==owner)g->approved=true;
}
void bridge_gate_end(bridge_pair_gate_t *g,uint32_t owner) {
    if(owner && g->owner==owner){g->owner=0;g->approved=false;}
}
