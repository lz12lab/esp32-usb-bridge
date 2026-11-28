#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool bridge_auth_valid(const uint8_t *preamble, size_t length, const char *token);
#ifdef __cplusplus
}
#endif
