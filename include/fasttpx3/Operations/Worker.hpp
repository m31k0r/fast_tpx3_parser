#pragma once
#include <thread>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/QueueUtility/QueueConcepts.hpp>
#include <fasttpx3/QueueUtility/QueueMessage.hpp>
#include <fasttpx3/Utility/AdaptivBackoff.hpp>
#include <fasttpx3/Utility/ThreadStats.hpp>

namespace fasttpx3 {


template <class Work, class InQueue, class OutQueue>
class Worker {
    InQueue& in;
    OutQueue& out;
    Work work;
    std::unique_ptr<ThreadStats> stats =
        std::make_unique<ThreadStats>("Trigger worker");
    std::jthread worker;

   public:
    const ThreadStats& thread_stats() const { return *stats; }
    Worker(Work t_work, InQueue& t_in, OutQueue& t_out)
        : in(t_in), out(t_out), work(std::move(t_work)) {
        worker = std::jthread([this](const std::stop_token& stop_token) {
            pthread_setname_np(pthread_self(), "Worker");
            uint64_t previous_seq_nr [[maybe_unused]] = 0;
            IdleTimer idle(*stats);
            while (not stop_token.stop_requested()) {
                U64BatchPtr ba;
                if (not in.front()) idle.empty();
                if (in.front()) {
                    idle.got_message();
                    auto message = std::move(*in.front());
                    in.pop();
                    if (std::holds_alternative<EndOfStream>(message)) {
                        adaptive_backoff backoff;
                        while (not out.try_push(EndOfStream{})) {
                            backoff.pause();
                            if (stop_token.stop_requested()) return;
                        }
                        return;
                    }
                    if (std::holds_alternative<NewFile>(message)) {
                       adaptive_backoff backoff;
                       while (not out.try_push(std::get<NewFile>(message))) {
                           backoff.pause();
                           if (stop_token.stop_requested()) return;
                       }
                       continue;
                   }
                    if (std::holds_alternative<Flush>(message)) {
                        adaptive_backoff backoff;
                        while (not out.try_push(Flush{})) {
                            backoff.pause();
                            if (stop_token.stop_requested()) return;
                        }
                        continue;
                    }
                    ba = std::move(std::get<U64BatchPtr>(message));
                }
                if (ba) {
                    const auto old_seq [[maybe_unused]] = ba->sequence_number;
                    auto res = work.parse(std::move(ba));
                    DEBUG_ASSERT(res);
                    DEBUG_ASSERT(res->sequence_number == old_seq);
                    previous_seq_nr = old_seq;
                    stats->batches.fetch_add(1, std::memory_order_relaxed);
                    push_blocking(out, std::move(res), stop_token, *stats);
                }
            }
        });
    }
};

}  // namespace fasttpx3
