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
#include <fasttpx3/Utility/ThreadStats.hpp>
#include <memory>

namespace fasttpx3 {


template<typename HitQueue, typename TriggerQueue, typename HitOutQueue ,typename TriggerOutQueue>
class Delay {
    enum class Step { Continue, Finished, Stopped };

    Extractor<HitQueue, HitBatchPtr> hit_extractor;
    Extractor<TriggerQueue, TriggerBatchPtr> trigger_extractor;
    Injector<HitOutQueue, HitBatchPtr, Batch_Pool<HitBatch>, Hit> hit_inj;
    Injector<TriggerOutQueue, TriggerBatchPtr, Batch_Pool<TriggerBatch>, Trigger> trigger_inj;

    uint16_t diff_trigger_type;
    uint16_t delay_trigger_type;

    uint64_t last_delay_time = 0;
    bool has_delay_time = false;
    uint64_t diff_time = 0;
    std::unique_ptr<ThreadStats> stats = std::make_unique<ThreadStats>("Delay/merge");
    std::jthread m_thread;

    Batch_Pool<TriggerBatch> trigger_pool_;
    Batch_Pool<HitBatch> hit_pool_;

    bool push_waiting(auto &inj, auto item, const std::stop_token &stop) {
        if (inj.try_push(item)) return true;
        stats->blocked.begin();
        bool pushed = false;
        while (not (pushed = inj.try_push(item))) {
            if (stop.stop_requested()) break;
        }
        stats->blocked.end();
        return pushed;
    }

    bool at_boundary(const auto &extractor) const {
        return extractor.boundary() != QueueBoundary::None;
    }

    Step finish_boundary(std::stop_token stop) {
        const auto boundary = hit_extractor.boundary();
        DEBUG_ASSERT(boundary == trigger_extractor.boundary(),
               "Mismatched hit and trigger stream boundaries");
        if (boundary == QueueBoundary::EndOfStream) {
            hit_inj.finish(stop);
            trigger_inj.finish(stop);
            return Step::Finished;
        }
        if (boundary == QueueBoundary::Flush) {
            if (not hit_inj.flush(stop)) return Step::Stopped;
            if (not trigger_inj.flush(stop)) return Step::Stopped;
            hit_extractor.consume_boundary();
            trigger_extractor.consume_boundary();
        }
        if (boundary == QueueBoundary::NewFile) {
            DEBUG_ASSERT(hit_extractor.file_message().filename ==
                   trigger_extractor.file_message().filename,
                   "Mismatched hit and trigger files");
            hit_inj.new_file(hit_extractor.file_message().filename, stop);
            trigger_inj.new_file(hit_extractor.file_message().filename, stop);
            hit_extractor.consume_boundary();
            trigger_extractor.consume_boundary();
            last_delay_time = 0;
            has_delay_time = false;
            diff_time = 0;
        }
        return Step::Continue;
    }

    // Process trailing triggers or finish at a shared boundary.
    Step handle_missing_hit(const auto &first_trigger, std::stop_token stop) {
        //trigger_extractor.drain();
        if (not at_boundary(hit_extractor)) {
            if (trigger_extractor.size()>= QUEUE_SIZE) {
                trigger_extractor.drain();
            }
            return Step::Continue;
        }
        if (first_trigger) {
            return process_trigger(first_trigger, stop);
        } else if (at_boundary(trigger_extractor)) {
            return finish_boundary(stop);
        }
        return Step::Continue;
    }
    Step handle_missing_trigger(const auto &first_hit, std::stop_token stop) {
        //hit_extractor.drain();
        if (not at_boundary(trigger_extractor)) {
            if (hit_extractor.size()>= QUEUE_SIZE) {
                hit_extractor.drain();
            }
            return Step::Continue;
        }
        if (first_hit) {
            return emit_hit(first_hit, stop);
        } else if (at_boundary(hit_extractor)) {
            return finish_boundary(stop);
        }
        return Step::Continue;
    }

    Step emit_hit(HitIterator hit,
                  std::stop_token stop) {
        const bool matched = has_delay_time && hit.toa() <= last_delay_time;
        hit.trigger_diff(matched ? diff_time : 0);
        hit.delay(matched ? last_delay_time - hit.toa() : 0);
        if (has_delay_time && not matched) {
            std::cerr<<"Timing missmatch "<<last_delay_time<<"<"<<hit.toa()<<std::endl;
        }
        if (not push_waiting(hit_inj, hit, stop)) return Step::Stopped;
        hit_extractor.pop();
        return Step::Continue;
    }
    Step emit_trigger(TriggerIterator trigger,
              std::stop_token stop) {
        trigger.delay(has_delay_time && trigger.toa() <= last_delay_time
                          ? last_delay_time - trigger.toa()
                          : 0);
        if (not push_waiting(trigger_inj, trigger, stop)) return Step::Stopped;
        trigger_extractor.pop();
        return Step::Continue;
    }

    Step process_trigger(TriggerIterator trigger, std::stop_token stop) {
        if (trigger.type() == diff_trigger_type) {
            diff_time = has_delay_time && trigger.toa() >= last_delay_time
                            ? trigger.toa() - last_delay_time
                            : 0;
        } else if (trigger.type() == delay_trigger_type) {
            last_delay_time = trigger.toa();
            has_delay_time = true;
            diff_time = 0;
        }
        return emit_trigger(trigger, stop);
    }


    Step step(std::stop_token stop) {
        const TriggerIterator first_trigger = trigger_extractor.front();
        const HitIterator first_hit = hit_extractor.front();

        if (not first_hit) return handle_missing_hit(first_trigger, stop);
        // Wait until the next trigger is known or triggers have ended.
        if (not first_trigger) {
            return handle_missing_trigger(first_hit, stop);
        }

        if (first_trigger.type() != delay_trigger_type) {
            return process_trigger(first_trigger, stop);
        }
        if (first_trigger.type() == diff_trigger_type ||
            not has_delay_time || first_hit.toa() > last_delay_time) {
            return process_trigger(first_trigger, stop);
        }

        const auto result = emit_hit(first_hit, stop);
        return result;
    }

    void run(std::stop_token stop) {
        pthread_setname_np(pthread_self(), "Delay");
        IdleTimer idle(*stats);
        while (not stop.stop_requested()) {
            const auto before = hit_extractor.counter + trigger_extractor.counter;
            if (step(stop) != Step::Continue) return;
            // No hit or trigger consumed: the stage is waiting for input.
            if (hit_extractor.counter + trigger_extractor.counter == before) {
                idle.empty();
            } else {
                idle.got_message();
                stats->batches.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

public:
    const ThreadStats &thread_stats() const { return *stats; }

    Delay(HitQueue &hit, TriggerQueue &trigger, HitOutQueue &hit_out,TriggerOutQueue &trigger_out, uint16_t diff_trigger_type, uint16_t delay_trigger_type)
        : hit_extractor(hit),
          trigger_extractor(trigger),
          hit_inj(hit_out, hit_pool_),
          trigger_inj(trigger_out, trigger_pool_),
          diff_trigger_type(diff_trigger_type),
          delay_trigger_type(delay_trigger_type), trigger_pool_(BATCH_POOL_SIZE), hit_pool_(BATCH_POOL_SIZE) {
        m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    ~Delay() {
        std::cout<< "Parsed events: " <<
            hit_extractor.counter<<" hits " << trigger_extractor.counter<<" triggers" <<std::endl;
    }
};

}  // namespace fasttpx3
