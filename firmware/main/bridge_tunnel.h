#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
esp_err_t bridge_tunnel_start(void);
const char *bridge_tunnel_state(void);
// One sample per source buffer, ending at destination-write acceptance or abort.
// count includes aborted buffers; bytes includes only accepted bytes. This is
// neither TCP acknowledgement latency nor a measurement of TLS encryption time.
// In-flight buffers are not included until they end; count == 0 does not prove
// there is no outstanding write. write_retry counts partial or retryable writes.
typedef struct {
    uint64_t count, total_us, max_us, errors, bytes, write_retry, lost;
} bridge_tunnel_latency_stats_t;
typedef struct {
    bridge_tunnel_latency_stats_t tls_to_local, local_to_tls;
} bridge_tunnel_diagnostics_t;
// Single try-lock. On false, output and all counters remain unchanged.
bool bridge_tunnel_take_diagnostics(bridge_tunnel_diagnostics_t *out);
#ifdef __cplusplus
}
#endif
