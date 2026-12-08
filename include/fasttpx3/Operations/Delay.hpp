#pragma once

#include <cstdint>
#include <iostream>
#include <stop_token>
#include <thread>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Batch/Batch_Pool.hpp>
#include <fasttpx3/Constants.hpp>
#include <fasttpx3/QueueUtility/Extractor.hpp>
#include <fasttpx3/QueueUtility/Injector.hpp>

namespace fasttpx3 {


    template<typename HitQueue, typename TriggerQueue, typename HitOutQueue ,typename TriggerOutQueue>
    class Delay {
        enum class Step { Continue, Finished, Stopped };

        HitQueue &hit_in;
        TriggerQueue &trigger_in;
        HitOutQueue &hit_out;
        TriggerOutQueue &trigger_out;
        std::unique_ptr<ThreadStats> stats;
        uint16_t diff_trigger_type;
        uint16_t delay_trigger_type;

        uint64_t last_delay_time = 0;
        uint64_t diff_time = 0;
        std::jthread m_thread;
        Batch_Pool<TriggerBatch> trigger_pool_;
        Batch_Pool<HitBatch> hit_pool_;
        void run(std::stop_token& stop) {
            bool terminate_trigger= false;
            bool terminate_hit = false;
            while (not stop.stop_requested()) {
                {
                    auto front = trigger_in.front();
                    if (front) {
                        auto message = std::move(*front);
                        if (std::holds_alternative<EndOfStream>(message)) {
                             terminate_trigger=true;
                        }
                        trigger_out.push(std::move(message));
                        trigger_in.pop();
                    }
                }
                {
                    auto front = hit_in.front();
                    if (front) {
                        auto message = std::move(*front);
                        if (std::holds_alternative<EndOfStream>(message)) {
                            terminate_hit=true;
                        }
                        hit_out.push(std::move(message));
                        hit_in.pop();
                    }
                }
                if (terminate_hit and terminate_trigger) {
                    hit_out.push(EndOfStream{});
                    trigger_out.push(EndOfStream{});
                    return;
                }
            }
        }
    public:
        Delay(HitQueue &hit, TriggerQueue &trigger, HitOutQueue &hit_out,TriggerOutQueue &trigger_out, uint16_t diff_trigger_type, uint16_t delay_trigger_type)
            : hit_in(hit),
              trigger_in(trigger),
              hit_out(hit_out),
              trigger_out(trigger_out),
              diff_trigger_type(diff_trigger_type),
              delay_trigger_type(delay_trigger_type), trigger_pool_(BATCH_POOL_SIZE), hit_pool_(BATCH_POOL_SIZE) {
            m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
            stats = std::make_unique<ThreadStats>("Delay");
        }
        const ThreadStats& thread_stats() const { return *stats; }
    };

}  // namespace fasttpx3
