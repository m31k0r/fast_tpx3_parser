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

#include "fasttpx3/Utility/SPSCQueue.h"


namespace {
    using namespace fasttpx3;

    template<typename HitQueue, typename TriggerQueue>
    class QueueSync {
        HitQueue &hit_queue;
        TriggerQueue &trigger_queue;

        std::deque<QueueMessage<TriggerBatchPtr>> owned_triggers;
        std::deque<QueueMessage<HitBatchPtr>> owned_hits;

        void drain() {
            if (trigger_queue.size() >= QUEUE_SIZE and trigger_queue.front()) {
                auto front = std::move(*trigger_queue.front());
                trigger_queue.pop();
                if (std::holds_alternative<TriggerBatchPtr>(front)) {
                    TriggerBatchPtr owned_trigger = Batch_Pool<TriggerBatch>::copy_batch(*std::get<TriggerBatchPtr>(std::move(front)));
                    owned_triggers.emplace_back(std::move(owned_trigger));
                } else {
                    owned_triggers.emplace_back(std::move(front));
                }
            }
            if (hit_queue.size() >= QUEUE_SIZE and hit_queue.front()) {
                auto front = std::move(*hit_queue.front());
                hit_queue.pop();
                if (std::holds_alternative<HitBatchPtr>(front)) {
                    HitBatchPtr owned_hit = Batch_Pool<HitBatch>::copy_batch(*std::get<HitBatchPtr>(std::move(front)));
                    owned_hits.emplace_back(std::move(owned_hit));
                } else {
                    owned_hits.emplace_back(std::move(front));
                }
            }
        }

        auto front_hit() {
            if (not owned_hits.empty()) {
                return &owned_hits.front();
            }
            const auto front = hit_queue.front();
            if (not front) { drain(); }
            return front;
        }

        auto front_trigger() {
            if (not owned_triggers.empty()) {
                return &owned_triggers.front();
            }
            const auto front = trigger_queue.front();
            if (not front) { drain(); }
            return front;
        }

        void pop_hit() {
            if (not owned_hits.empty()) {
                owned_hits.pop_front();
                return;
            }
            DEBUG_ASSERT(hit_queue.front());
            hit_queue.pop();
        }

        void pop_trigger() {
            if (not owned_triggers.empty()) {
                owned_triggers.pop_front();
                return;
            }
            DEBUG_ASSERT(trigger_queue.front());
            trigger_queue.pop();
        }

    public:
        struct HitAdaptor {
            QueueSync &owner;

            auto front() {
                return owner.front_hit();
            }

            auto pop() {
                owner.pop_hit();
            }
        };

        struct TriggerAdaptor {
            QueueSync &owner;

            auto front() {
                return owner.front_trigger();
            }

            auto pop() {
                owner.pop_trigger();
            }
        };

        HitAdaptor hit;
        TriggerAdaptor trigger;

        QueueSync(
            HitQueue &hits,
            TriggerQueue &triggers)
            : hit_queue(hits), trigger_queue(triggers), hit(*this), trigger(*this) {
        }
    };


    template<typename Queue, typename Iterator, typename BatchPtr>
    class BatchIterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = Iterator;
        using reference = const Iterator &;
        Queue &queue;
        BatchPtr batch_ptr;
        bool boundary = true;
        size_t idx = 0;

        void process_new() {
            adaptive_backoff backoff;
            while (true) {
                auto front = queue.front();
                if (front) {
                    if (std::holds_alternative<BatchPtr>(*front)) {
                        batch_ptr = std::move(std::get<BatchPtr>(*front));
                        queue.pop();
                        idx = 0;
                        //std::cout << "Processing new batch " << batch_ptr.get() << std::endl;
                        return;
                    }
                    //std::cout << "Processing Boundary" << std::endl;
                    boundary = true;
                    return;
                }
                backoff.pause();
            }
        }

        reference operator*() const {
            DEBUG_ASSERT(batch_ptr);
            reference Iter = batch_ptr->operator[](idx);
            return Iter;
        }

        BatchIterator &operator++() {
            if (++idx < (*batch_ptr).size) {
                return *this;
            }
            process_new();
            return *this;
        }

        bool operator==(const BatchIterator &other) const {
            if (boundary != other.boundary) { return false; }
            if (not boundary) {
                if (idx != other.idx) { return false; }
                if (batch_ptr.get() != other.batch_ptr.get()) { return false; }
            }
            return true;
        }

        bool operator!=(const BatchIterator &other) const {
            return !(*this == other);
        }

        BatchIterator(Queue &queue, bool boundary) : queue(queue), boundary(boundary) {
            if (not boundary) { process_new(); }
        };
    };
}

namespace fasttpx3 {
    template<typename HitQueue, typename TriggerQueue, typename HitOutQueue, typename TriggerOutQueue>
    class Delay {
        enum class Step { Continue, Finished, Stopped };

        QueueSync<HitQueue, TriggerQueue> in;
        HitOutQueue &hit_out;
        TriggerOutQueue &trigger_out;

        uint16_t diff_trigger_type;
        uint16_t delay_trigger_type;

        uint64_t last_delay_time = 0;
        bool has_delay_time = false;
        uint64_t diff_time = 0;
        std::unique_ptr<ThreadStats> stats = std::make_unique<ThreadStats>("Delay/merge");
        std::jthread m_thread;

        Batch_Pool<TriggerBatch> trigger_pool_;
        Batch_Pool<HitBatch> hit_pool_;


        void process_boundary(auto &queue) {
            auto fr = std::move(*queue.front());
            if (std::holds_alternative<EndOfStream>(fr)) {
                std::cout << "EoS" << std::flush;
                hit_out.push(EndOfStream{});
                trigger_out.push(EndOfStream{});
            } else if (std::holds_alternative<Flush>(fr)) {
                std::cout << "F" << std::flush;
            } else if (std::holds_alternative<NewFile>(fr)) {
                std::cout << "N" << std::flush;
            } else {
                PANIC("No Valid Option");
            }
            queue.pop();
        }

        void run(std::stop_token stop_token) {
            while (not stop_token.stop_requested()) {
                /*if (in.hit.front()) {
                    if (std::holds_alternative<HitBatchPtr>(*in.hit.front())) {
                        in.hit.pop();
                    } else
                    process_boundary(in.hit);
                }
                if (in.trigger.front()) {
                    if (std::holds_alternative<TriggerBatchPtr>(*in.trigger.front())) {
                        in.trigger.pop();
                    }else
                    process_boundary(in.trigger);
                }*/
                BatchIterator<decltype(in.hit), HitIterator, HitBatchPtr> hit_iter(in.hit, false);
                BatchIterator<decltype(in.hit), HitIterator, HitBatchPtr> hit_end(in.hit, true);

                BatchIterator<decltype(in.trigger), TriggerIterator, TriggerBatchPtr> trigger_iter(in.trigger, false);
                BatchIterator<decltype(in.trigger), TriggerIterator, TriggerBatchPtr> trigger_end(in.trigger, true);

                std::cout << "Iters done" << std::endl;
                {
                    while (hit_iter != hit_end && trigger_iter != trigger_end) {
                        HitIterator hi = *hit_iter;
                        TriggerIterator ti = *trigger_iter;
                        if (hi.toa() < ti.toa()) {
                            ++trigger_iter;
                        } else {
                            ++hit_iter;
                        }
                    }
                    std::cout << "At one end" << std::endl;
                    while (hit_iter != hit_end)
                        ++hit_iter;

                    while (trigger_iter != trigger_end)
                        ++trigger_iter;
                }
                std::cout << "At boundary" << std::endl;
                process_boundary(in.hit);
                process_boundary(in.trigger);
            }
        }

    public:
        const ThreadStats &thread_stats() const { return *stats; }

        Delay(HitQueue &hit, TriggerQueue &trigger, HitOutQueue &hit_out, TriggerOutQueue &trigger_out,
              uint16_t diff_trigger_type, uint16_t delay_trigger_type)
            : in(hit, trigger),
              hit_out(hit_out),
              trigger_out(trigger_out),
              diff_trigger_type(diff_trigger_type),
              delay_trigger_type(delay_trigger_type), trigger_pool_(BATCH_POOL_SIZE), hit_pool_(BATCH_POOL_SIZE) {
            m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
        }
    };
} // namespace fasttpx3
