#pragma once
#include <iostream>
#include <libassert/assert.hpp>
#include <stop_token>
#include <type_traits>

#include <fasttpx3/Constants.hpp>
#include <fasttpx3/QueueUtility/QueueConcepts.hpp>
#include <fasttpx3/QueueUtility/QueueMessage.hpp>
#include <fasttpx3/QueueUtility/Sequencer.hpp>
#include <fasttpx3/Utility/AdaptivBackoff.hpp>

namespace fasttpx3 {

template <typename OutQueue, typename BatchPtr, typename BatchPool, typename T>

class Injector {
    OutQueue &queue;
    BatchPool &pool;
    BatchPtr current_batch;
    Sequencer<BatchPtr> seq;
    bool finished = false;

    BatchPtr next_batch() {
        auto batch = pool.acquire_batch_blocking();
        seq(batch);
        return batch;
    };

    bool inject() {
        if constexpr (InQueueable<OutQueue, BatchPtr>) {
            if (not queue.try_push(std::move(current_batch))) {
                return false;
            }
        } else {
            if (not queue[current_batch->sequence_number % queue.size()]
                        .try_push(std::move(current_batch))) {
                return false;
            }
        }
        return true;
    }

    bool flush_batch(std::stop_token stop) {
        adaptive_backoff backoff;
        while (current_batch && not inject()) {
            if (stop.stop_requested()) return false;
            backoff.pause();
        }
        return true;
    }

   public:
    Injector(OutQueue &queue, BatchPool &pool) : queue(queue), pool(pool) {}
    bool flush(std::stop_token stop = {}) {
        if (finished) return true;
        if (not flush_batch(stop)) return false;
        adaptive_backoff backoff;
        if constexpr (InQueueable<OutQueue, EndOfStream>) {
            while (not queue.try_push(Flush{})) {
                if (stop.stop_requested()) return false;
                backoff.pause();
            }
        } else if constexpr (requires { queue.begin(); queue.end(); }) {
            for (auto &q : queue) {
                while (not q.try_push(Flush{})) {
                    if (stop.stop_requested()) return false;
                    backoff.pause();
                }
            }
        }
        return true;
    };
    bool finish(std::stop_token stop = {}) {
        if (finished) return true;
        if (not flush_batch(stop)) return false;
        adaptive_backoff backoff;
        if constexpr (InQueueable<OutQueue, EndOfStream>) {
            while (not queue.try_push(EndOfStream{})) {
                if (stop.stop_requested()) return false;
                backoff.pause();
            }
        } else {
            for (auto &q : queue) {
                while (not q.try_push(EndOfStream{})) {
                    if (stop.stop_requested()) return false;
                    backoff.pause();
                }
            }
        }
        finished = true;
        return true;
    }
    bool new_file(std::string file_name, std::stop_token stop = {}) {
        if (finished) return true;
        if (not flush_batch(stop)) return false;
        adaptive_backoff backoff;
        if constexpr (InQueueable<OutQueue, EndOfStream>) {
            while (not queue.try_push(NewFile{file_name})) {
                if (stop.stop_requested()) return false;
                backoff.pause();
            }
        } else {
            for (auto &q : queue) {
                while (not q.try_push(NewFile{file_name})) {
                    if (stop.stop_requested()) return false;
                    backoff.pause();
                }
            }
        }
        return true;
    }
    bool try_push(auto val);
};

template <typename OutQueue, typename BatchPtr, typename BatchPool, typename T>
inline bool Injector<OutQueue, BatchPtr, BatchPool, T>::try_push(auto val) {
    ASSERT(not finished, "Cannot push after EOF");
    if (not current_batch) {
        current_batch = next_batch();
    }

    if (current_batch->size >= BATCH_SIZE) {
        auto old_seq [[maybe_unused]] = current_batch->sequence_number;
        if (not inject()) return false;
        current_batch = next_batch();
        DEBUG_ASSERT(current_batch->size == 0,
                     "New Batch should have zero size");
        DEBUG_ASSERT(old_seq + 1 == current_batch->sequence_number,
                     "Sequence should be kept");
    }

    current_batch->push_back(val);
    return true;
}

}  // namespace fasttpx3
