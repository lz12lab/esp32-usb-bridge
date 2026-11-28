#pragma once
#include "bridge_tunnel.h"
#include <stdatomic.h>
#include <stddef.h>

enum tunnel_latency_direction { TUNNEL_TLS_TO_LOCAL, TUNNEL_LOCAL_TO_TLS };
typedef struct {
    atomic_flag gate;
    atomic_uint lost[2];
    bridge_tunnel_diagnostics_t values;
} tunnel_latency_accumulator_t;
#define TUNNEL_LATENCY_INITIALIZER { .gate = ATOMIC_FLAG_INIT }
typedef struct {
    int64_t started_us;
    uint64_t bytes, write_retry;
    bool active;
} tunnel_latency_token_t;
// Tokens are owned by one relay task. Partial writes and retryable failures never
// reset their source-read timestamp. No payload, allocation or logging is used.
static inline void tunnel_latency_begin(tunnel_latency_token_t *token, int64_t now) {
    *token = (tunnel_latency_token_t){ .started_us = now, .active = true };
}
static inline void tunnel_latency_accept(tunnel_latency_token_t *token, size_t bytes) { token->bytes += bytes; }
static inline void tunnel_latency_retry(tunnel_latency_token_t *token) { token->write_retry++; }
static inline void tunnel_latency_finish(tunnel_latency_accumulator_t *stats, enum tunnel_latency_direction direction,
                                        tunnel_latency_token_t *token, int64_t now, bool error) {
    if (!token->active) return;
    token->active = false;
    // Never wait behind the monitoring task or another relay. The 32-bit lost
    // counters are independently exchanged by consume; no 64-bit atomics needed.
    if (atomic_flag_test_and_set_explicit(&stats->gate, memory_order_acquire)) {
        atomic_fetch_add_explicit(&stats->lost[direction], 1, memory_order_relaxed);
        return;
    }
    bridge_tunnel_latency_stats_t *value = direction == TUNNEL_TLS_TO_LOCAL
        ? &stats->values.tls_to_local : &stats->values.local_to_tls;
    const uint64_t elapsed = now > token->started_us ? (uint64_t)(now - token->started_us) : 0;
    value->count++;
    value->total_us += elapsed;
    if (elapsed > value->max_us) value->max_us = elapsed;
    value->errors += error;
    value->bytes += token->bytes;
    value->write_retry += token->write_retry;
    atomic_flag_clear_explicit(&stats->gate, memory_order_release);
}
static inline bool tunnel_latency_take(tunnel_latency_accumulator_t *stats, bridge_tunnel_diagnostics_t *out) {
    if (!out || atomic_flag_test_and_set_explicit(&stats->gate, memory_order_acquire)) return false;
    *out = stats->values;
    stats->values = (bridge_tunnel_diagnostics_t){0};
    out->tls_to_local.lost = atomic_exchange_explicit(&stats->lost[TUNNEL_TLS_TO_LOCAL], 0, memory_order_relaxed);
    out->local_to_tls.lost = atomic_exchange_explicit(&stats->lost[TUNNEL_LOCAL_TO_TLS], 0, memory_order_relaxed);
    atomic_flag_clear_explicit(&stats->gate, memory_order_release);
    return true;
}
