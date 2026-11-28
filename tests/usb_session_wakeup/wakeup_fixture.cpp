#include <atomic>
#include <condition_variable>
#include <deque>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <variant>
#include "usbipdcpp/TransportDiagnostics.h"

enum class FirstEvent { Waiting, Returned };
struct Observation {
    std::promise<FirstEvent> event;
    bool reported = false; // Only the consumer thread reports events.
    void report(FirstEvent value) {
        if (!reported) { reported = true; event.set_value(value); }
    }
};
class ObservableConditionVariable {
    std::condition_variable cv_;
public:
    Observation* observation = nullptr;
    template<class Predicate>
    void wait(std::unique_lock<std::mutex>& lock, Predicate predicate) {
        // Same predicate/wait loop as condition_variable::wait(lock, pred).
        while (!predicate()) {
            if (observation) observation->report(FirstEvent::Waiting);
            cv_.wait(lock);
        }
    }
    void notify_all() { cv_.notify_all(); }
};

namespace usbipdcpp {
using error_code = std::error_code;
struct UsbIpResponse {
    struct UsbIpRetSubmit { int seqnum; TransportDiagnostics::Token transport_timing; };
    using RetVariant = std::variant<UsbIpRetSubmit>;
};
class Session {
public:
    std::deque<UsbIpResponse::RetVariant> write_buffer, read_buffer;
    std::mutex swap_mutex;
    ObservableConditionVariable data_available_cv;
    // Kept so the original broken methods can also compile for the red phase.
    std::atomic_bool has_data{false};
    std::atomic_bool should_immediately_stop{false};
    void enqueue_ret_submit(UsbIpResponse::UsbIpRetSubmit&&);
    void wakeup_sender();
    std::optional<UsbIpResponse::RetVariant> sender_get_data(error_code&);
};
}

// PRODUCTION_METHODS

static auto consume(usbipdcpp::Session& session, Observation& observation) {
    session.data_available_cv.observation = &observation;
    return std::async(std::launch::async, [&session, &observation] {
        usbipdcpp::error_code ec;
        auto response = session.sender_get_data(ec);
        observation.report(FirstEvent::Returned);
        return response;
    });
}
static void stop(usbipdcpp::Session& session) {
    // Acquiring the mutex also guarantees any observed wait has registered.
    { std::lock_guard lock(session.swap_mutex); session.should_immediately_stop = true; }
    session.data_available_cv.notify_all();
}
static bool exactly_one(usbipdcpp::Session& session,
                        const std::optional<usbipdcpp::UsbIpResponse::RetVariant>& response) {
    return response && std::get<usbipdcpp::UsbIpResponse::UsbIpRetSubmit>(*response).seqnum == 42 &&
           session.write_buffer.empty() && session.read_buffer.empty();
}

int main() {
    int failures = 0;
    usbipdcpp::TransportDiagnostics::consume();
    {
        usbipdcpp::Session session;
        session.enqueue_ret_submit({42, {}});
        auto queued = usbipdcpp::TransportDiagnostics::snapshot().ret_submit;
        if (queued.pending != 1 || queued.max_pending != 1) {
            std::cerr << "FAIL: real enqueue did not begin response timing\n";
            return 1;
        }
        usbipdcpp::error_code ec;
        auto response = session.sender_get_data(ec);
        auto moved = usbipdcpp::TransportDiagnostics::snapshot().ret_submit;
        if (!exactly_one(session, response) || moved.pending != 1 || moved.lost != 0) return 1;
        response.reset(); // Disconnect/queue drop without sending.
        auto dropped = usbipdcpp::TransportDiagnostics::consume().ret_submit;
        if (dropped.pending != 0 || dropped.lost != 1 || dropped.count != 0) return 1;
    }
    {
        usbipdcpp::Session session;
        // Callback has enqueued a response but has not yet called notify.
        session.enqueue_ret_submit({42, {}});
        Observation observation;
        auto receiver = consume(session, observation);
        bool returned = observation.event.get_future().get() == FirstEvent::Returned;
        if (!returned) stop(session); // Rescue the deliberately broken baseline.
        auto response = receiver.get();
        if (!returned || !exactly_one(session, response)) {
            std::cerr << "FAIL: queued response waited for a separate notification\n";
            ++failures;
        }
    }
    {
        usbipdcpp::Session session;
        // Late notify after a batch was consumed must not make an empty queue
        // appear ready, which would spin the production sender.
        session.wakeup_sender();
        Observation observation;
        auto receiver = consume(session, observation);
        bool waited = observation.event.get_future().get() == FirstEvent::Waiting;
        if (waited) {
            session.enqueue_ret_submit({42, {}});
            session.wakeup_sender();
        }
        auto response = receiver.get();
        if (!waited || !exactly_one(session, response)) {
            std::cerr << "FAIL: late notification returned from an empty queue\n";
            ++failures;
        }
    }
    {
        usbipdcpp::Session session;
        Observation observation;
        auto receiver = consume(session, observation);
        bool waited = observation.event.get_future().get() == FirstEvent::Waiting;
        stop(session);
        if (!waited || receiver.get().has_value()) {
            std::cerr << "FAIL: stopping did not unblock an idle sender\n";
            ++failures;
        }
    }
    if (failures) return 1;
    std::cout << "PASS: production queue-before-notify, late-notify, and stop-wakeup regressions\n";
}
