#pragma once
#include <stdbool.h>
bool bridge_valid_wifi(const char *ssid, const char *password);
bool bridge_valid_tailkey(const char *key);
bool bridge_valid_token(const char *token);
/* The marker is persisted atomically with its complete configured credentials. */
const char *bridge_registration_authkey(const char *configured_key, bool registered);
int bridge_record_registration(bool *registered, bool connected, const char *configured_key,
                               int (*commit)(void *context), void *context);

bool bridge_needs_setup(const char *ssid, const char *password, const char *tailkey);

#include <stdint.h>
typedef struct { uint32_t pressed_at; bool held, fired; } bridge_button_t;
typedef enum { BRIDGE_BUTTON_NONE, BRIDGE_BUTTON_LONG, BRIDGE_BUTTON_SHORT } bridge_button_event_t;
bridge_button_event_t bridge_button_update(bridge_button_t *button, bool pressed, uint32_t now_ms);

bool bridge_keep_registration(bool registered, const char *old_key, const char *new_key);
