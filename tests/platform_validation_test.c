#include <assert.h>
#include <string.h>
#include "platform_validation.h"
static int commits, commit_result;
static int commit_registration(void *ctx) { assert(ctx == &commits); commits++; return commit_result; }
int main(void) {
    /* New or incomplete network settings must enter AP setup without BOOT;
       a saved valid LAN-only or Tailnet configuration must boot as station. */
    assert(bridge_needs_setup("", "", ""));
    assert(bridge_needs_setup("Home", "short", ""));
    assert(bridge_needs_setup("Home", "12345678", "invalid"));
    assert(!bridge_needs_setup("Home", "12345678", ""));
    assert(!bridge_needs_setup("Home", "12345678", "tskey-auth-abc123"));
    assert(!bridge_needs_setup("Open", "", ""));
    assert(bridge_valid_wifi("Home", "12345678"));
    assert(bridge_valid_wifi("Open", ""));
    assert(!bridge_valid_wifi("", "12345678"));
    assert(!bridge_valid_wifi("Home", "short"));
    assert(!bridge_valid_wifi("123456789012345678901234567890123", "12345678"));
    assert(bridge_valid_tailkey(""));
    assert(bridge_valid_tailkey("tskey-auth-abc123"));
    assert(!bridge_valid_tailkey("invalid"));
    assert(!bridge_valid_tailkey("tskey-auth-abc\n"));
    assert(bridge_valid_token("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    assert(!bridge_valid_token("0123456789abcdef"));
    assert(!bridge_valid_token("G123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));
    char unterminated[256]; memset(unterminated, 'a', sizeof unterminated);
    assert(!bridge_valid_tailkey(unterminated));
    char longpw[66]; memset(longpw,'a',65); longpw[65]=0;
    assert(!bridge_valid_wifi("home",longpw));
    assert(!strcmp(bridge_registration_authkey("tskey-auth-abc", false), "tskey-auth-abc"));
    assert(!strcmp(bridge_registration_authkey("tskey-auth-abc", true), ""));
    assert(!strcmp(bridge_registration_authkey("", false), ""));
    bridge_button_t button = {0};
    assert(!bridge_button_update(&button, true, 100));
    assert(!bridge_button_update(&button, true, 5099));
    assert(bridge_button_update(&button, true, 5100));
    assert(!bridge_button_update(&button, true, 6000));
    assert(!bridge_button_update(&button, false, 6001));
    assert(!bridge_button_update(&button, true, 7000));
    assert(!bridge_button_update(&button, false, 8000));
    assert(!bridge_button_update(&button, true, 9000));
    assert(!bridge_button_update(&button, true, 13999));
    assert(bridge_button_update(&button, true, 14000));
    assert(!bridge_button_update(&button, false, 14001));
    assert(!bridge_button_update(&button, true, UINT32_MAX-999));
    assert(bridge_button_update(&button, true, 4000));
    assert(bridge_keep_registration(true, "tskey-auth-abc", "tskey-auth-abc"));
    assert(!bridge_keep_registration(false, "tskey-auth-abc", "tskey-auth-abc"));
    assert(!bridge_keep_registration(true, "tskey-auth-abc", "tskey-auth-new"));
    assert(!bridge_keep_registration(true, "tskey-auth-abc", ""));
    assert(!bridge_keep_registration(true, NULL, "tskey-auth-abc"));
    assert(!bridge_keep_registration(true, "tskey-auth-abc", NULL));
    bool registered = false;
    assert(bridge_record_registration(&registered, false, "tskey-auth-abc", commit_registration, &commits) == 0);
    assert(!registered && commits == 0);
    assert(bridge_record_registration(&registered, true, "", commit_registration, &commits) == 0);
    assert(!registered && commits == 0);
    commit_result = 71;
    assert(bridge_record_registration(&registered, true, "tskey-auth-abc", commit_registration, &commits) == 71);
    assert(!registered && commits == 1);
    commit_result = 0;
    assert(bridge_record_registration(&registered, true, "tskey-auth-abc", commit_registration, &commits) == 0);
    assert(registered && commits == 2);
    assert(bridge_record_registration(&registered, true, "tskey-auth-abc", commit_registration, &commits) == 0);
    assert(registered && commits == 2);
    return 0;
}
