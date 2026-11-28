// Compile the real tunnel in this translation unit so test-only fault controls
// can hold its private diagnostics lock. Production contains no test hooks.
#include "lwip/sockets.h"
#include <stdatomic.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>

static atomic_int local_write_mode;
static atomic_uint local_write_attempts;
static ssize_t host_local_send(int fd, const void *buffer, size_t length, int flags) {
    const int mode = atomic_load(&local_write_mode);
    const unsigned attempt = atomic_fetch_add(&local_write_attempts, 1);
    if (mode == 2 || (mode == 1 && !(attempt & 1))) {
        if (mode == 2 && attempt == 0) { puts("LOCAL_TEST_BLOCKED"); fflush(stdout); }
        errno = EAGAIN; return -1;
    }
    if (mode == 1 && length > 3) length = 3;
    return send(fd, buffer, length, flags);
}
#define send host_local_send
#include "../../firmware/main/bridge_tunnel.c"
#undef send

void host_tunnel_local_mode(int mode) {
    atomic_store(&local_write_attempts, 0);
    atomic_store(&local_write_mode, mode);
}
bool host_tunnel_hold_stats(void) {
    return !atomic_flag_test_and_set_explicit(&latency.gate, memory_order_acquire);
}
void host_tunnel_release_stats(void) { atomic_flag_clear_explicit(&latency.gate, memory_order_release); }
