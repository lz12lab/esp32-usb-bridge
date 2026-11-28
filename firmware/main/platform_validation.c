#include "platform_validation.h"
#include <stddef.h>
#include <string.h>
static size_t bounded_length(const char *s, size_t limit) {
    if (!s) return limit;
    size_t n = 0;
    while (n < limit && s[n]) ++n;
    return n;
}
static bool lowerhex(const char *s, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}
bool bridge_valid_wifi(const char *ssid, const char *password) {
    size_t s = bounded_length(ssid, 33), p = bounded_length(password, 65);
    return s > 0 && s <= 32 && (p == 0 || (p >= 8 && p <= 63) || (p == 64 && lowerhex(password, p)));
}
bool bridge_valid_tailkey(const char *key) {
    size_t n = bounded_length(key, 256);
    if (!n) return true; /* Explicit LAN-only operation. */
    if (n >= 256 || n <= 11 || memcmp(key, "tskey-auth-", 11)) return false;
    for (size_t i = 11; i < n; ++i)
        if (!((key[i] >= 'a' && key[i] <= 'z') || (key[i] >= 'A' && key[i] <= 'Z') ||
              (key[i] >= '0' && key[i] <= '9') || key[i] == '-')) return false;
    return true;
}
bool bridge_valid_token(const char *token) {
    return bounded_length(token, 65) == 64 && lowerhex(token, 64);
}

const char *bridge_registration_authkey(const char *configured_key, bool registered) {
    return registered ? "" : configured_key;
}
int bridge_record_registration(bool *registered, bool connected, const char *configured_key,
                               int (*commit)(void *context), void *context) {
    if (*registered || !connected || !configured_key || !configured_key[0]) return 0;
    int result = commit(context);
    if (result == 0) *registered = true;
    return result;
}

bool bridge_needs_setup(const char *ssid, const char *password, const char *tailkey) {
    return !bridge_valid_wifi(ssid, password) || !bridge_valid_tailkey(tailkey);
}

bridge_button_event_t bridge_button_update(bridge_button_t *button, bool pressed, uint32_t now_ms) {
    if (!pressed) {
        uint32_t duration=(uint32_t)(now_ms-button->pressed_at);
        bool short_press=button->held && !button->fired && duration>=50 && duration<1000;
        button->held=false;button->fired=false;
        return short_press ? BRIDGE_BUTTON_SHORT : BRIDGE_BUTTON_NONE;
    }
    if (!button->held) { button->held = true; button->pressed_at = now_ms; }
    if (!button->fired && (uint32_t)(now_ms - button->pressed_at) >= 5000) {
        button->fired = true;
        return BRIDGE_BUTTON_LONG;
    }
    return BRIDGE_BUTTON_NONE;
}

bool bridge_keep_registration(bool registered, const char *old_key, const char *new_key) {
    return registered && old_key && new_key && new_key[0] && strcmp(old_key, new_key) == 0;
}
