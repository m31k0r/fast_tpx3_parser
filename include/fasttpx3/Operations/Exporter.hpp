#pragma once
#include <atomic>
#include <fstream>
#include <iostream>
#include <stop_token>
#include <thread>
#include <variant>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/QueueUtility/QueueConcepts.hpp>
#include <fasttpx3/QueueUtility/QueueMessage.hpp>
#include <fasttpx3/Utility/AdaptivBackoff.hpp>
#include <fasttpx3/Utility/ThreadStats.hpp>
#include <memory>
#include <string>

namespace fasttpx3 {


#define MAX_EXPORT 1000
//#define MAX_EXPORT std::numeric_limits<size_t>::max()
template <typename Queue, typename BatchPtr>
class Exporter {
    size_t counter_batch = 0;
    size_t counter = 0;
    std::unique_ptr<ThreadStats> stats;
    IdleTimer idle;
    std::jthread m_thread;
    std::atomic_size_t received_flushes = 0;
    std::ofstream outfile;

    size_t cut_counter = 0;


    void consume(const BatchPtr& batch) {
        ++counter_batch;
        counter += batch->size;
        for (size_t i = 0; i < batch->size; ++i) {
            cut_counter++;
            if (cut_counter<MAX_EXPORT)
                if constexpr (std::is_same_v<BatchPtr, HitBatchPtr>) {
                    outfile << Hit(batch->operator[](i)) << "\n";
                }
            if constexpr (std::is_same_v<BatchPtr, TriggerBatchPtr>) {
                outfile << Trigger(batch->operator[](i)) << "\n";
            }

        }
    }

   public:
    const ThreadStats& thread_stats() const { return *stats; }
    std::stop_token get_stop_token() { return m_thread.get_stop_token(); }
    bool operator()(Queue& queue) {
        if constexpr (SCQueueable<Queue, QueueMessage<BatchPtr>>) {
            if (auto* message = queue.front()) {
                idle.got_message();
                if (std::holds_alternative<EndOfStream>(*message)) {
                    queue.pop();
                    return true;
                }
                if (std::holds_alternative<Flush>(*message)) {
                    outfile.flush();
                    received_flushes.fetch_add(1);
                }
                if (std::holds_alternative<NewFile>(*message)) {
                    outfile << std::get<NewFile>(*message).filename << "\n";
                    cut_counter=0;
                }
                if (std::holds_alternative<BatchPtr>(*message)) {
                    consume(std::get<BatchPtr>(*message));
                    stats->batches.fetch_add(1, std::memory_order_relaxed);
                }
                queue.pop();
            } else {
                idle.empty();
            }
        } else {
            if (auto* batch = queue.front()) {
                idle.got_message();
                consume(*batch);
                queue.pop();
                stats->batches.fetch_add(1, std::memory_order_relaxed);
            } else {
                idle.empty();
            }
        }
        return false;
    }

    void start(Queue& queue) {
        m_thread = std::jthread([this, &queue](std::stop_token stop) {
            pthread_setname_np(pthread_self(), "Sink");
            while (not stop.stop_requested()) {
                if ((*this)(queue)) return;
            }
        });
    }
    void wait() {
        if (m_thread.joinable()) m_thread.join();
    }
    void wait_for_flush() {
        adaptive_backoff backoff;
        for (;;) {
            auto count = received_flushes.load();
            if (count == 0) {
                backoff.pause();
            } else if (
                received_flushes.compare_exchange_weak(count, count - 1)) {
                return;
            }
        }
    }
    ~Exporter() {
        std::cout << "Received " << counter_batch << " batches with " << counter
                  << " events\n";
    }
    explicit Exporter(std::string name = "Exporter")
        : stats(std::make_unique<ThreadStats>(std::move(name))),
          idle(*stats),
          outfile(std::is_same_v<BatchPtr, HitBatchPtr>? "hits.csv": "trigger.csv") {
        outfile << "toa, tot, x, y, delay, trigger_diff\n";
    }
};

}  // namespace fasttpx3
