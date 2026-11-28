#pragma once
#include <cstddef>
#include <mutex>
namespace usbipdcpp {
// A shared bound across sessions, including zero-length URBs. An allocation
// failure terminates that USB/IP request/session; it never grows without limit.
class TransferBudget {
    std::mutex mutex_;
    std::size_t bytes_=0, count_=0;
    const std::size_t max_bytes_, max_count_;
public:
    TransferBudget(std::size_t bytes, std::size_t count):max_bytes_(bytes),max_count_(count) {}
    bool reserve(std::size_t bytes) {
        std::lock_guard<std::mutex> guard(mutex_);
        if(count_>=max_count_ || bytes>max_bytes_-bytes_) return false;
        bytes_+=bytes; ++count_; return true;
    }
    void release(std::size_t bytes) {
        std::lock_guard<std::mutex> guard(mutex_);
        bytes_-=bytes; --count_;
    }
};
}
