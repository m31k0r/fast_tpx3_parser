#pragma once
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <libassert/assert.hpp>
#include <thread>

#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Constants.hpp>
#include <fasttpx3/Parsing/ParseHits.hpp>
#include <fasttpx3/QueueUtility/QueueConcepts.hpp>
#include <fasttpx3/QueueUtility/QueueMessage.hpp>
#include <fasttpx3/Utility/AdaptivBackoff.hpp>
#include <fasttpx3/Utility/Buffer.hpp>
#include <fasttpx3/Utility/ThreadStats.hpp>

namespace fasttpx3 {


inline auto Compare = [](PreParsed &a, PreParsed &b) { return a.toa < b.toa; };

template<typename InQueue, typename OutQueue, typename Camera>
    requires SCQueueable<InQueue, QueueMessage<U64BatchPtr> > &&
             SCQueueable<OutQueue, QueueMessage<HitBatchPtr> >
class Sort {
    int in_out = 0;
    InQueue &m_hit_queue;
    OutQueue &m_sorted_hit_queue;
    ParseHit<Camera> parsehit;
    Batch_Pool<HitBatch> &pool;

    Buffer<PreParsed, BATCH_SIZE> buffer_;
    std::array<PreParsed, BATCH_SIZE> buffer2_;
    bool buffer_filled = false;
    std::unique_ptr<ThreadStats> stats;
    std::jthread m_thread;

public:
    const ThreadStats &thread_stats() const { return *stats; }

    Sort(InQueue &input_queue, OutQueue &output_queue,
         Batch_Pool<HitBatch> &pool, Camera &camera, uint8_t chip = 0)
        : m_hit_queue(input_queue),
          m_sorted_hit_queue(output_queue),
          parsehit(pool, camera, chip),
          pool(pool),
          stats(std::make_unique<ThreadStats>("Sorter " + std::to_string(chip))) {
    }

    void sort_emit(U64BatchPtr batch, std::stop_token stop) {
        DEBUG_ASSERT(batch->size == BATCH_SIZE);
        size_t n = batch->size;
        std::transform(
            batch->begin(), batch->end(), buffer2_.begin(),
            [this](uint64_t t_data) { return parsehit.parse(t_data); });
        std::sort(buffer2_.begin(), buffer2_.begin() + n, Compare);

        std::merge(buffer2_.begin(), buffer2_.begin() + n, buffer_.middle(),
                   buffer_.end(), buffer_.begin(), Compare);

        auto hit_batch =
                parsehit.parse_no_toa(buffer_.begin(), buffer_.middle());
        std::transform(buffer_.begin(), buffer_.middle(),
                       hit_batch->toa.begin(), [](auto b) { return b.toa; });

        in_out -= hit_batch->size;
        ASSERT(in_out >= 0);
        push_blocking(m_sorted_hit_queue, std::move(hit_batch), stop, *stats);
    }

    void fill_buffer(U64BatchPtr batch) {
        in_out += batch->size;
        DEBUG_ASSERT(batch->size == BATCH_SIZE);
        std::transform(
            batch->begin(), batch->end(), buffer_.middle(),
            [this](uint64_t t_data) { return parsehit.parse(t_data); });
        std::sort(buffer_.middle(), buffer_.end(), Compare);
        buffer_filled = true;
    };

    void flush_with_no_buffer(U64BatchPtr batch, std::stop_token stop) {
        in_out+= batch->size;
        const auto n = batch->size;
        std::transform(
            batch->begin(), batch->end(), buffer2_.begin(),
            [this](uint64_t t_data) { return parsehit.parse(t_data); });
        std::sort(buffer2_.begin(), buffer2_.begin() + n, Compare);
        auto hit_batch =
                parsehit.parse_no_toa(buffer2_.begin(), buffer2_.begin() + n);
        std::transform(buffer2_.begin(), buffer2_.begin() + n,
                       hit_batch->toa.begin(),
                       [](auto b) { return b.toa; });
        ASSERT(hit_batch->size == n);
        in_out -= hit_batch->size;
        ASSERT(in_out == 0);
        push_blocking(m_sorted_hit_queue, std::move(hit_batch), stop, *stats);
    }

    void flush_with_buffer(std::stop_token stop) {
        auto hit_batch = parsehit.parse_no_toa(
            buffer_.middle(), buffer_.end());
        std::transform(buffer_.middle(), buffer_.end(),
                       hit_batch->toa.begin(),
                       [](auto b) { return b.toa; });
        in_out -= hit_batch->size;
        push_blocking(m_sorted_hit_queue, std::move(hit_batch), stop, *stats);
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

                    U64BatchPtr batch =
                            std::move(std::get<U64BatchPtr>(message));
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

                        auto hit_batch = parsehit.parse_no_toa(
                            buffer_.middle(),
                            buffer_.middle() + batch_size);
                        std::transform(buffer_.middle(),
                                       buffer_.middle() + batch_size,
                                       hit_batch->toa.begin(),
                                       [](auto b) { return b.toa; });
                        DEBUG_ASSERT(hit_batch->size == batch_size);
                        in_out -= hit_batch->size;
                        DEBUG_ASSERT(in_out >= 0);
                        push_blocking(m_sorted_hit_queue, std::move(hit_batch), stop, *stats);
                    }
                }
            }
        );
    }
};

}  // namespace fasttpx3
