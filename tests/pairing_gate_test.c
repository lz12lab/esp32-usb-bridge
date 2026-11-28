#include <assert.h>
#include <stdint.h>
#include "pairing_gate.h"
#include "platform_validation.h"
int main(void) {
    bridge_pair_gate_t g={0};
    assert(!bridge_gate_current(&g,0));
    uint32_t a=bridge_gate_begin(&g,10);assert(a);
    assert(!bridge_gate_begin(&g,11));
    assert(bridge_gate_poll(&g,a,12)==BRIDGE_PAIR_WAIT);
    bridge_gate_confirm(&g,a+1,13);assert(bridge_gate_poll(&g,a,14)==BRIDGE_PAIR_WAIT);
    bridge_gate_confirm(&g,a,15);assert(bridge_gate_poll(&g,a,16)==BRIDGE_PAIR_APPROVED);
    assert(bridge_gate_poll(&g,a,17)==BRIDGE_PAIR_EXPIRED);
    uint32_t b=bridge_gate_begin(&g,20);assert(b && b!=a);
    bridge_gate_confirm(&g,a,21);assert(bridge_gate_poll(&g,b,22)==BRIDGE_PAIR_WAIT);
    bridge_gate_end(&g,a);assert(bridge_gate_current(&g,23)==b);
    bridge_gate_end(&g,b);assert(!bridge_gate_current(&g,24));
    b=bridge_gate_begin(&g,100);assert(bridge_gate_poll(&g,b,60099)==BRIDGE_PAIR_WAIT);
    bridge_gate_confirm(&g,b,60100);assert(bridge_gate_poll(&g,b,60100)==BRIDGE_PAIR_EXPIRED);
    b=bridge_gate_begin(&g,UINT32_MAX-100);assert(bridge_gate_poll(&g,b,59898)==BRIDGE_PAIR_WAIT);
    assert(bridge_gate_poll(&g,b,59899)==BRIDGE_PAIR_EXPIRED);
    bridge_button_t button={0};
    assert(bridge_button_update(&button,true,0)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,false,20)==BRIDGE_BUTTON_NONE); /* bounce */
    assert(bridge_button_update(&button,true,100)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,false,150)==BRIDGE_BUTTON_SHORT);
    assert(bridge_button_update(&button,false,160)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,true,200)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,false,1199)==BRIDGE_BUTTON_SHORT);
    assert(bridge_button_update(&button,true,2000)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,false,3000)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,true,4000)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,true,8999)==BRIDGE_BUTTON_NONE);
    assert(bridge_button_update(&button,true,9000)==BRIDGE_BUTTON_LONG);
    assert(bridge_button_update(&button,false,9100)==BRIDGE_BUTTON_NONE);
    /* Press begins without request. Creating a request mid-press must not approve it. */
    uint32_t armed=bridge_gate_current(&g,10000);assert(!armed);
    b=bridge_gate_begin(&g,10010);bridge_gate_confirm(&g,armed,10050);
    assert(bridge_gate_poll(&g,b,10051)==BRIDGE_PAIR_WAIT);
    bridge_gate_end(&g,b);
    return 0;
}
