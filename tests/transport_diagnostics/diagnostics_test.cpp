#include "usbipdcpp/TransportDiagnostics.h"
#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <utility>

static void require(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
struct TestClock {
    using duration = std::chrono::microseconds;
    using time_point = std::chrono::time_point<TestClock>;
    static time_point now() noexcept { return time_point(duration(100)); }
    static time_point at(std::int64_t us) { return time_point(duration(us)); }
};
using D = usbipdcpp::BasicTransportDiagnostics<TestClock>;

static void elapsed_and_window_carry() {
    D::consume();
    D::Token first(D::Stage::NativeControl, TestClock::at(100));
    D::Token second(D::Stage::NativeControl, TestClock::at(200));
    first.finish(false, TestClock::at(350));
    auto a = D::consume().native_control;
    require(a.available && a.count == 1 && a.total_us == 250 && a.max_us == 250,
            "completed attempt did not record elapsed time");
    require(a.errors == 0 && a.pending == 1 && a.max_pending == 2 && a.lost == 0,
            "first window gauges/counts incorrect");
    auto b = D::snapshot().native_control;
    require(b.count == 0 && b.pending == 1 && b.max_pending == 1,
            "consume lost the cross-window pending attempt");
    second.finish(true, TestClock::at(500));
    auto c = D::consume().native_control;
    require(c.count == 1 && c.total_us == 300 && c.errors == 1 && c.pending == 0 && c.max_pending == 1,
            "second-window error/pending accounting incorrect");
    second.finish(true, TestClock::at(600));
    require(D::consume().native_control.count == 0, "double finish recorded twice");
}

static void moves_drop_exactly_one_sample() {
    D::consume();
    {
        D::Token first(D::Stage::RetSubmit, TestClock::at(100));
        D::Token moved(std::move(first));
        first.discard();
        D::Token destination(D::Stage::RetSubmit, TestClock::at(200));
        destination = std::move(moved); // Replacing one pending sample loses exactly that sample.
        destination.finish(false, TestClock::at(400));
        D::Token abandoned(D::Stage::RetSubmit, TestClock::at(400));
    }
    auto a = D::consume().ret_submit;
    require(a.count == 1 && a.total_us == 300 && a.pending == 0 && a.lost == 2 && a.max_pending == 2,
            "moving or dropping metadata leaked/doubled a pending sample");
    {
        D::Token bad_clock(D::Stage::RetSubmit, TestClock::at(200));
        bad_clock.finish(false, TestClock::at(100));
    }
    auto b = D::consume().ret_submit;
    require(b.count == 0 && b.pending == 0 && b.lost == 1,
            "invalid elapsed sample must be dropped once and return pending");
}

static void consume_races_completions_without_losing_gauges() {
    D::consume();
    constexpr unsigned workers = 4, attempts = 30000;
    std::atomic<unsigned> done{0};
    std::array<std::thread, workers> threads;
    for (auto& thread : threads) {
        thread = std::thread([&] {
            for (unsigned i = 0; i < attempts; ++i) {
                D::Token sample(D::Stage::NativeControl, TestClock::at(100));
                sample.finish(i % 2 != 0, TestClock::at(105));
            }
            done.fetch_add(1);
        });
    }
    std::uint64_t count = 0, lost = 0;
    auto take = [&] {
        auto a = D::consume().native_control;
        if (!a.available) return;
        require(a.max_pending >= a.pending, "consume reset peak below current pending");
        require(a.total_us == a.count * 5 && a.errors <= a.count,
                "consume tore elapsed/error counters");
        count += a.count; lost += a.lost;
    };
    while (done.load() != workers) { take(); std::this_thread::yield(); }
    for (auto& thread : threads) thread.join();
    take();
    auto final = D::snapshot().native_control;
    require(final.available && final.pending == 0, "contention completion leaked pending");
    require(count + lost == workers * attempts, "completed+dropped sample total changed under contention");
    std::cout << "contention: completed=" << count << " dropped=" << lost << " pending=0\n";
}

int main() {
    elapsed_and_window_carry();
    moves_drop_exactly_one_sample();
    consume_races_completions_without_losing_gauges();
    std::cout << "PASS: transport diagnostics timing, RAII ownership, window carry and contention\n";
}
