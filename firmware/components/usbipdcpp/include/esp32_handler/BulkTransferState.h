#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace usbipdcpp {

// Logical USB/IP bulk progress. A physical IN transfer can have extra capacity
// in its final packet, but only requested bytes belong to the logical request.
class BulkTransferState {
public:
    explicit BulkTransferState(std::size_t requested) : requested_(requested) {}

    bool prepare(std::size_t capacity, std::uint16_t mps, bool is_in) {
        if (mps == 0 || capacity < mps || completed_ >= requested_) return false;
        const auto aligned_capacity = capacity - capacity % mps;
        chunk_requested_ = std::min(requested_ - completed_, aligned_capacity);
        chunk_submitted_ = chunk_requested_;
        if (is_in && chunk_submitted_ % mps != 0)
            chunk_submitted_ += mps - chunk_submitted_ % mps;
        return true;
    }

    // Caller validates actual <= chunk_submitted and only calls this after a
    // successful USB completion. A short packet ends the logical request.
    bool complete(std::size_t actual) {
        completed_ += std::min(actual, chunk_requested_);
        return actual == chunk_submitted_ && completed_ < requested_;
    }

    std::size_t requested() const { return requested_; }
    std::size_t completed() const { return completed_; }
    std::size_t chunk_requested() const { return chunk_requested_; }
    std::size_t chunk_submitted() const { return chunk_submitted_; }
    bool final_chunk() const { return completed_ + chunk_requested_ == requested_; }

private:
    std::size_t requested_;
    std::size_t completed_ = 0;
    std::size_t chunk_requested_ = 0;
    std::size_t chunk_submitted_ = 0;
};

} // namespace usbipdcpp
