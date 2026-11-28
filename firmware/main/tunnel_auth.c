#include "tunnel_auth.h"
#include <string.h>
bool bridge_auth_valid(const uint8_t *p, size_t n, const char *token) {
    if (!p || !token || n != 68 || strlen(token) != 64) return false;
    unsigned difference = 0;
    for (size_t i = 0; i < 4; ++i) difference |= p[i] ^ (uint8_t)"UBR1"[i];
    for (size_t i = 0; i < 64; ++i) {
        unsigned char c = (unsigned char)token[i];
        difference |= (unsigned)(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')));
        difference |= p[i + 4] ^ c;
    }
    return difference == 0;
}
