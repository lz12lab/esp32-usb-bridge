#include "tunnel_latency.h"
#include <assert.h>
#include <stdio.h>
#include <pthread.h>
#include <sched.h>

static tunnel_latency_accumulator_t concurrent = TUNNEL_LATENCY_INITIALIZER;
static atomic_uint writers_done;
static void *produce(void *arg) {
    const enum tunnel_latency_direction direction = (enum tunnel_latency_direction)(uintptr_t)arg;
    for (unsigned i = 0; i < 20000; ++i) {
        tunnel_latency_token_t token = {0};
        tunnel_latency_begin(&token, 100);
        tunnel_latency_accept(&token, 1);
        tunnel_latency_finish(&concurrent, direction, &token, 107, false);
    }
    atomic_fetch_add(&writers_done, 1);
    return NULL;
}
static void accumulate(bridge_tunnel_diagnostics_t *total, const bridge_tunnel_diagnostics_t *sample) {
    total->tls_to_local.count += sample->tls_to_local.count;
    total->tls_to_local.lost += sample->tls_to_local.lost;
    total->local_to_tls.count += sample->local_to_tls.count;
    total->local_to_tls.lost += sample->local_to_tls.lost;
    assert(sample->tls_to_local.bytes == sample->tls_to_local.count);
    assert(sample->local_to_tls.bytes == sample->local_to_tls.count);
    assert(sample->tls_to_local.total_us == 7 * sample->tls_to_local.count);
    assert(sample->local_to_tls.total_us == 7 * sample->local_to_tls.count);
}
static void concurrent_consume_and_finish(void) {
    pthread_t writers[2];
    assert(!pthread_create(&writers[0], NULL, produce, (void *)(uintptr_t)TUNNEL_TLS_TO_LOCAL));
    assert(!pthread_create(&writers[1], NULL, produce, (void *)(uintptr_t)TUNNEL_LOCAL_TO_TLS));
    bridge_tunnel_diagnostics_t total = {0}, sample;
    while (atomic_load(&writers_done) != 2) {
        if (tunnel_latency_take(&concurrent, &sample)) accumulate(&total, &sample);
        sched_yield();
    }
    assert(!pthread_join(writers[0], NULL) && !pthread_join(writers[1], NULL));
    assert(tunnel_latency_take(&concurrent, &sample)); accumulate(&total, &sample);
    assert(total.tls_to_local.count + total.tls_to_local.lost == 20000);
    assert(total.local_to_tls.count + total.local_to_tls.lost == 20000);
}

int main(void) {
    tunnel_latency_accumulator_t stats = TUNNEL_LATENCY_INITIALIZER;
    tunnel_latency_token_t token = {0};
    bridge_tunnel_diagnostics_t out;
    tunnel_latency_begin(&token, 100);
    tunnel_latency_accept(&token, 3);
    tunnel_latency_retry(&token);
    tunnel_latency_retry(&token);
    tunnel_latency_accept(&token, 7);
    tunnel_latency_finish(&stats, TUNNEL_TLS_TO_LOCAL, &token, 250, false);
    assert(!token.active);
    assert(tunnel_latency_take(&stats, &out));
    assert(out.tls_to_local.count == 1);
    assert(out.tls_to_local.total_us == 150 && out.tls_to_local.max_us == 150);
    assert(out.tls_to_local.bytes == 10 && out.tls_to_local.write_retry == 2);
    assert(out.tls_to_local.errors == 0 && out.local_to_tls.count == 0);
    // Finishing twice is harmless, and consume resets only completed samples.
    tunnel_latency_finish(&stats, TUNNEL_TLS_TO_LOCAL, &token, 999, true);
    tunnel_latency_begin(&token, 300);
    assert(tunnel_latency_take(&stats, &out) && out.tls_to_local.count == 0);
    tunnel_latency_accept(&token, 4);
    tunnel_latency_finish(&stats, TUNNEL_LOCAL_TO_TLS, &token, 500, true);
    assert(tunnel_latency_take(&stats, &out));
    assert(out.local_to_tls.count == 1 && out.local_to_tls.errors == 1);
    assert(out.local_to_tls.total_us == 200 && out.local_to_tls.bytes == 4);
    // A busy collector neither waits nor changes the supplied output.
    atomic_flag_test_and_set(&stats.gate);
    out.tls_to_local.count = 987;
    assert(!tunnel_latency_take(&stats, &out) && out.tls_to_local.count == 987);
    tunnel_latency_begin(&token, 600);
    tunnel_latency_finish(&stats, TUNNEL_TLS_TO_LOCAL, &token, 700, false);
    assert(!token.active);
    atomic_flag_clear(&stats.gate);
    assert(tunnel_latency_take(&stats, &out));
    assert(out.tls_to_local.count == 0 && out.tls_to_local.lost == 1);
    assert(tunnel_latency_take(&stats, &out) && out.tls_to_local.lost == 0);
    concurrent_consume_and_finish();
    puts("tunnel latency: completion, partial/retry, abort, consume, busy-drop and 40000 concurrent samples passed");
}
