#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <utility>

namespace usbipdcpp {
// In-memory timing only: no allocation, payload inspection, logging, blocking
// lock, or calls into USB/network/session code. The clock parameter permits
// deterministic host tests; production uses the monotonic steady_clock.
template<class Clock = std::chrono::steady_clock>
class BasicTransportDiagnostics {
public:
    enum class Stage { NativeControl, RetSubmit };
    using TimePoint = typename Clock::time_point;
    struct Aggregate {
        std::uint64_t count = 0, total_us = 0, max_us = 0, errors = 0;
        std::uint32_t pending = 0, max_pending = 0, lost = 0;
        bool available = true;
    };
    struct Snapshot { Aggregate native_control, ret_submit; };

private:
    struct State {
        std::atomic_flag busy = ATOMIC_FLAG_INIT;
        std::atomic<std::uint32_t> pending{0}, max_pending{0}, lost{0};
        // Only accessed while busy is acquired. Avoid 64-bit atomic operations
        // on the 32-bit ESP32; the gauges still return on a failed try-lock.
        std::uint64_t count = 0, total_us = 0, max_us = 0, errors = 0;
    };
    static State& state(Stage stage) noexcept {
        static State states[2];
        return states[stage == Stage::NativeControl ? 0 : 1];
    }
    static void raise_peak(State& s, std::uint32_t pending) noexcept {
        auto peak = s.max_pending.load(std::memory_order_relaxed);
        // Lock-free max, not waiting for the aggregation lock. A failed strong
        // CAS observes another update; a larger peak ends the loop immediately.
        while (peak < pending && !s.max_pending.compare_exchange_strong(
                peak, pending, std::memory_order_relaxed)) {}
    }
    static Aggregate read(State& s, bool consume) noexcept {
        Aggregate a;
        if (s.busy.test_and_set(std::memory_order_acquire)) {
            // Reading a window is not a transfer sample: do not increment lost.
            // Leave the whole window intact for the next summary attempt.
            a.available = false;
            return a;
        }
        a.count = s.count; a.total_us = s.total_us; a.max_us = s.max_us; a.errors = s.errors;
        a.lost = consume ? s.lost.exchange(0, std::memory_order_relaxed)
                         : s.lost.load(std::memory_order_relaxed);
        a.max_pending = consume ? s.max_pending.exchange(0, std::memory_order_relaxed)
                                : s.max_pending.load(std::memory_order_relaxed);
        a.pending = s.pending.load(std::memory_order_relaxed);
        if (a.max_pending < a.pending) a.max_pending = a.pending;
        if (consume) {
            s.count = s.total_us = s.max_us = s.errors = 0;
            // Retain attempts that cross the reporting boundary. Starts racing
            // this exchange update the next window's peak independently.
            raise_peak(s, a.pending);
        }
        s.busy.clear(std::memory_order_release);
        return a;
    }

public:
    // Metadata follows existing response/callback ownership; no side map and
    // no seqnum/session collision. Moving invalidates the source. Destroying or
    // overwriting an unfinished token drops exactly one sample and its gauge.
    class Token {
        State* state_ = nullptr;
        TimePoint started_{};
    public:
        Token() noexcept = default;
        Token(Stage stage, TimePoint started = Clock::now()) noexcept { start(stage, started); }
        Token(const Token&) = delete;
        Token& operator=(const Token&) = delete;
        Token(Token&& other) noexcept : state_(std::exchange(other.state_, nullptr)), started_(other.started_) {}
        Token& operator=(Token&& other) noexcept {
            if (this != &other) {
                discard();
                state_ = std::exchange(other.state_, nullptr);
                started_ = other.started_;
            }
            return *this;
        }
        ~Token() { discard(); }

        void start(Stage stage, TimePoint started = Clock::now()) noexcept {
            discard();
            state_ = &state(stage);
            started_ = started;
            const auto pending = state_->pending.fetch_add(1, std::memory_order_relaxed) + 1;
            raise_peak(*state_, pending);
        }
        void finish(bool error = false, TimePoint completed = Clock::now()) noexcept {
            auto* s = std::exchange(state_, nullptr);
            if (!s) return;
            // Always return the gauge, including lock contention/invalid time.
            s->pending.fetch_sub(1, std::memory_order_relaxed);
            if (completed < started_) {
                s->lost.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            const auto us = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(completed - started_).count());
            if (s->busy.test_and_set(std::memory_order_acquire)) {
                s->lost.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            ++s->count; s->total_us += us;
            if (s->max_us < us) s->max_us = us;
            if (error) ++s->errors;
            s->busy.clear(std::memory_order_release);
        }
        void discard() noexcept {
            auto* s = std::exchange(state_, nullptr);
            if (!s) return;
            s->pending.fetch_sub(1, std::memory_order_relaxed);
            s->lost.fetch_add(1, std::memory_order_relaxed);
        }
    };
    static TimePoint now() noexcept { return Clock::now(); }
    // count/errors/elapsed/lost are completed/dropped samples in this window.
    // pending is a live gauge. max_pending includes cross-window attempts.
    // available=false leaves that stage's window unconsumed; callers may skip
    // it and retry later. Snapshot never consumes either stage.
    static Snapshot snapshot() noexcept {
        return {read(state(Stage::NativeControl), false), read(state(Stage::RetSubmit), false)};
    }
    static Snapshot consume() noexcept {
        return {read(state(Stage::NativeControl), true), read(state(Stage::RetSubmit), true)};
    }
};
using TransportDiagnostics = BasicTransportDiagnostics<>;
}
