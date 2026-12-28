#pragma once
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <libassert/assert.hpp>
#include <thread>

#include <fasttpx3/Utility/SPSCQueue.h>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Constants.hpp>
#include <fasttpx3/QueueUtility/QueueConcepts.hpp>
#include <fasttpx3/QueueUtility/QueueMessage.hpp>
#include <fasttpx3/Utility/AdaptivBackoff.hpp>
#include <fasttpx3/Utility/Buffer.hpp>
#include <fasttpx3/Utility/ThreadStats.hpp>

namespace fasttpx3 {

inline auto Compare = [](auto &a, auto &b) { return a.toa < b.toa; };

// template <typename InQueue, typename OutQueue, typename Camera>
using InQueue =
    rigtorp::SPSCQueue<fasttpx3::QueueMessage<fasttpx3::U64ToaBatchPtr>>;
using OutQueue =
    rigtorp::SPSCQueue<fasttpx3::QueueMessage<fasttpx3::U64ToaBatchPtr>>;
using U64Toa = U64ToaBatch::U64Toa;
class Sort {
    int in_out = 0;
    InQueue &m_hit_queue;
    OutQueue &m_sorted_hit_queue;
    Batch_Pool<U64ToaBatch> pool;

    Buffer<U64Toa, BATCH_SIZE> buffer_;
    bool buffer_filled = false;
    std::unique_ptr<ThreadStats> stats;
    std::jthread m_thread;

   public:
    const ThreadStats &thread_stats() const { return *stats; }

    Sort(InQueue &input_queue, OutQueue &output_queue, uint8_t chip = 0)
        : m_hit_queue(input_queue),
          m_sorted_hit_queue(output_queue),
          pool(BATCH_POOL_SIZE),
          stats(std::make_unique<ThreadStats>("Sorter " +
                                              std::to_string(chip))) {}

    void sort_emit(U64ToaBatchPtr batch, std::stop_token stop) {
        size_t n = batch->size;
        std::sort(batch->begin(), batch->end(), Compare);
        std::merge(batch->begin(), batch->end(), buffer_.middle(),
                   buffer_.end(), buffer_.begin(), Compare);
        auto out_batch = pool.acquire_batch_blocking();
        std::copy_n(buffer_.begin(), n, out_batch->begin());
        out_batch->size = n;
        in_out -= out_batch->size;
        ASSERT(in_out >= 0);
        push_blocking(m_sorted_hit_queue, std::move(out_batch), stop, *stats);
    }

    void fill_buffer(U64ToaBatchPtr batch) {
        in_out += batch->size;
        DEBUG_ASSERT(batch->size == BATCH_SIZE);
        size_t n = batch->size;
        std::sort(batch->begin(), batch->end(), Compare);
        std::copy_n(batch->begin(), n, buffer_.middle());
        batch->size = n;
        buffer_filled = true;
    };

    void flush_with_no_buffer(U64ToaBatchPtr batch, std::stop_token stop) {
        in_out += batch->size;
        const auto n = batch->size;
        std::sort(batch->begin(), batch->end(), Compare);
        ASSERT(batch->size == n);
        in_out -= batch->size;
        ASSERT(in_out == 0);
        push_blocking(m_sorted_hit_queue, std::move(batch), stop, *stats);
    }

    void flush_with_buffer(std::stop_token stop) {
        auto batch = pool.acquire_batch_blocking();
        std::copy_n(buffer_.middle(), BATCH_SIZE, batch->begin());
        batch->size = BATCH_SIZE;
        in_out -= batch->size;
        push_blocking(m_sorted_hit_queue, std::move(batch), stop, *stats);
        buffer_filled = false;
    }

    void eos(std::stop_token stop) {
        if (buffer_filled) {
            flush_with_buffer(stop);
        }
        push_blocking(m_sorted_hit_queue, EndOfStream{}, stop, *stats);
    }

    void new_file(NewFile message, std::stop_token stop) {
        if (buffer_filled) {
            flush_with_buffer(stop);
        }
        push_blocking(m_sorted_hit_queue, message, stop, *stats);
    }

    void flush(std::stop_token stop) {
        if (buffer_filled) {
            flush_with_buffer(stop);
        }
        push_blocking(m_sorted_hit_queue, Flush{}, stop, *stats);
    }

    void start_worker() {
        m_thread = std::jthread([this](std::stop_token stop) {
            pthread_setname_np(pthread_self(), "Sorter");
            IdleTimer idle(*stats);
            while (not stop.stop_requested()) {
                if (not m_hit_queue.front()) {
                    idle.empty();
                    continue;
                }
                idle.got_message();
                auto message = std::move(*m_hit_queue.front());
                m_hit_queue.pop();
                if (std::holds_alternative<EndOfStream>(message)) {
                    eos(stop);
                    return;
                }
                if (std::holds_alternative<NewFile>(message)) {
                    new_file(std::get<NewFile>(message), stop);
                    continue;
                }
                if (std::holds_alternative<Flush>(message)) {
                    flush(stop);
                    continue;
                }

                U64ToaBatchPtr batch = std::move(std::get<U64ToaBatchPtr>(message));
                DEBUG_ASSERT(batch);
                const auto batch_size = batch->size;
                if (batch_size == 0) continue;
                stats->batches.fetch_add(1, std::memory_order_relaxed);

                if (not buffer_filled and batch_size == BATCH_SIZE) {
                    fill_buffer(std::move(batch));
                    continue;
                }
                if (not buffer_filled and batch_size != BATCH_SIZE) {
                    flush_with_no_buffer(std::move(batch), stop);
                    continue;
                }

                in_out += batch->size;
                if (batch->size == BATCH_SIZE)
                    sort_emit(std::move(batch), stop);
                else {
                    sort_emit(std::move(batch), stop);
                    buffer_filled = false;
                    auto out_batch = pool.acquire_batch_blocking();
                    out_batch->size = batch_size;
                    std::copy_n(buffer_.middle(), batch_size, out_batch->begin());
                    DEBUG_ASSERT(hit_batch->size == batch_size);
                    in_out -= out_batch->size;
                    DEBUG_ASSERT(in_out >= 0);
                    push_blocking(m_sorted_hit_queue, std::move(out_batch),
                                  stop, *stats);
                }
            }
        });
    }
};

}  // namespace fasttpx3
