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

    Extractor<HitQueue, HitBatchPtr> hit_extractor;
    Extractor<TriggerQueue, TriggerBatchPtr> trigger_extractor;
    Injector<HitOutQueue, HitBatchPtr, Batch_Pool<HitBatch>, Hit> hit_inj;
    Injector<TriggerOutQueue, TriggerBatchPtr, Batch_Pool<TriggerBatch>, Trigger> trigger_inj;

    uint16_t diff_trigger_type;
    uint16_t delay_trigger_type;

    uint64_t last_delay_time = 0;
    uint64_t diff_time = 0;
    std::jthread m_thread;

    Batch_Pool<TriggerBatch> trigger_pool_;
    Batch_Pool<HitBatch> hit_pool_;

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
            hit_extractor.consume_boundary();
            trigger_extractor.consume_boundary();
            last_delay_time = 0;
            diff_time = 0;
        }
        return Step::Continue;
    }

    // No hit available: drop trailing triggers or finish at a shared boundary.
    Step handle_missing_hit(const auto &first_trigger, std::stop_token stop) {
        //trigger_extractor.drain();
        if (not at_boundary(hit_extractor)) return Step::Continue;
        if (first_trigger) {
            emit_trigger(first_trigger, stop);
            trigger_extractor.pop();
        } else if (at_boundary(trigger_extractor)) {
            return finish_boundary(stop);
        }
        return Step::Continue;
    }
    Step handle_missing_trigger(const auto &first_hit, std::stop_token stop) {
        //hit_extractor.drain();
        if (not at_boundary(trigger_extractor)) return Step::Continue;
        if (first_hit) {
            emit_hit(first_hit, stop);
            hit_extractor.pop();
        } else if (at_boundary(hit_extractor)) {
            return finish_boundary(stop);
        }
        return Step::Continue;
    }

    // Hit lies between the previous trigger (last_delay_time) and the next
    // one; trigger_diff is the interval between them, 0 if there is no next.
    Step emit_hit(HitIterator hit,
                  std::stop_token stop) {
        hit.trigger_diff(diff_time);
        if (not last_delay_time == 0) { DEBUG_ASSERT(hit.toa()<=last_delay_time); }
        hit.delay(last_delay_time == 0 ? 0 : last_delay_time - hit.toa());
        while (not hit_inj.try_push(hit)) {
            if (stop.stop_requested()) return Step::Stopped;
        }
        hit_extractor.pop();
        return Step::Continue;
    }
    Step emit_trigger(TriggerIterator trigger,
              std::stop_token stop) {
        if (not last_delay_time == 0) { DEBUG_ASSERT(hit.toa()<=last_delay_time); }
        trigger.delay(last_delay_time == 0 ? 0 : last_delay_time - trigger.toa());
        while (not trigger_inj.try_push(trigger)) {
            if (stop.stop_requested()) return Step::Stopped;
        }
        hit_extractor.pop();
        return Step::Continue;
    }


    Step step(std::stop_token stop) {
        const TriggerIterator first_trigger = trigger_extractor.front();
        const HitIterator first_hit = hit_extractor.front();

        if (not first_hit) return handle_missing_hit(first_trigger, stop);
        // Wait until the next trigger is known or triggers have ended.
        if (not first_trigger) {
            return handle_missing_trigger(first_hit, stop);
        }

        if (first_trigger.type() == diff_trigger_type) {
            diff_time = first_trigger.toa() - last_delay_time;
            emit_trigger(first_trigger, stop);
            trigger_extractor.pop();
            return Step::Continue;
        }
        if (first_trigger.type() != delay_trigger_type) {
            emit_trigger(first_trigger, stop);
            trigger_extractor.pop();
            return Step::Continue;
        }
        if (first_hit.toa() > last_delay_time) {
            last_delay_time = first_trigger.toa();
            diff_time = 0;
            emit_trigger(first_trigger, stop);
            trigger_extractor.pop();
            return Step::Continue;
        }

        const auto result = emit_hit(first_hit, stop);
        return result;
    }

    void run(std::stop_token stop) {
        pthread_setname_np(pthread_self(), "Delay");
        while (not stop.stop_requested()) {
            if (step(stop) != Step::Continue) return;
        }
    }

public:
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
