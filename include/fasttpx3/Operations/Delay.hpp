#pragma once

#include <cstdint>
#include <deque>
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
#include <optional>
#include <type_traits>

#include "fasttpx3/Utility/SPSCQueue.h"


namespace {
    using namespace fasttpx3;

    template <typename HitQueue, typename TriggerQueue>
    class QueueSync {
        template <typename Queue, typename BatchPtr>
        class Stream {
            using Message = QueueMessage<BatchPtr>;
            using Batch = typename BatchPtr::element_type;
            Queue &queue;
            std::optional<Message> current;
            std::deque<Message> overflow;

        public:
            explicit Stream(Queue &queue) : queue(queue) {}

            Message *front() {
                if (current) return &*current;
                if (not overflow.empty()) return &overflow.front();
                auto *message = queue.front();
                if (not message) return nullptr;
                current.emplace(std::move(*message));
                queue.pop();
                return &*current;
            }

            void pop() {
                if (current) {
                    current.reset();
                } else {
                    DEBUG_ASSERT(not overflow.empty());
                    overflow.pop_front();
                }
            }

            void spill_one() {
                auto *message = queue.front();
                if (not message) return;
                overflow.emplace_back(std::visit([](const auto &value) -> Message {
                    using Value = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<Value, BatchPtr>) {
                        DEBUG_ASSERT(value);
                        return Batch_Pool<Batch>::copy_batch(*value);
                    } else {
                        return value;
                    }
                }, *message));
                queue.pop();
            }
        };

        Stream<HitQueue, HitBatchPtr> hits;
        Stream<TriggerQueue, TriggerBatchPtr> triggers;

    public:
        struct HitAdaptor {
            QueueSync& owner;
            QueueMessage<HitBatchPtr>* front() {
                auto *message = owner.hits.front();
                if (not message) owner.triggers.spill_one();
                return message;
            }
            void pop() {
                owner.hits.pop();
            }
        };
        struct TriggerAdaptor {
            QueueSync& owner;
            QueueMessage<TriggerBatchPtr>* front() {
                auto *message = owner.triggers.front();
                if (not message) owner.hits.spill_one();
                return message;
            }
            void pop() {
                owner.triggers.pop();
            }
        };

        HitAdaptor hit;
        TriggerAdaptor trigger;
        QueueSync(
            HitQueue &hits,
            TriggerQueue &triggers)
            : hits(hits), triggers(triggers), hit(*this), trigger(*this) {}


    };


    template<typename Queue, typename Iterator, typename BatchPtr>
    class BatchIterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = Iterator;
        using reference = const Iterator&;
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
                        std::cout<<"Processing new batch "<<batch_ptr.get()<<std::endl;
                        return;
                    }
                    std::cout<<"Processing Boundary"<<std::endl;
                    boundary = true;
                    return;
                }
                backoff.pause();
            }
        }
        reference operator*() const {
            return (*batch_ptr)[idx];
        }

        BatchIterator& operator++() {
            if (idx < (*batch_ptr).size) {
                idx++;
                return *this;
            }
            process_new();
            return *this;
        }

        bool operator==(const BatchIterator& other) const {
            if (boundary != other.boundary) {return false;}
            if (not boundary) {
                if (idx != other.idx) {return false;}
                if (batch_ptr.get() != other.batch_ptr.get()) {return false;}
            }
            return true;
        }

        bool operator!=(const BatchIterator& other) const {
            return !(*this == other);
        }
        BatchIterator(Queue &queue, bool boundary):queue(queue),boundary(boundary) {
            if (not boundary) {process_new();}
        };
    };
}
namespace fasttpx3 {


template<typename HitQueue, typename TriggerQueue, typename HitOutQueue ,typename TriggerOutQueue>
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
            std::cout<<"EoS"<<std::flush;
            hit_out.push(EndOfStream{});
            trigger_out.push(EndOfStream{});
        }else
        if (std::holds_alternative<Flush>(fr)) {
            std::cout<<"F"<<std::flush;
        }else
        if (std::holds_alternative<NewFile>(fr)) {
            std::cout<<"N"<<std::flush;
        }else {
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
        BatchIterator<decltype(in.trigger), TriggerIterator, TriggerBatchPtr> trigger_iter(in.trigger, false);

        BatchIterator<decltype(in.hit), HitIterator, HitBatchPtr> hit_end(in.hit, true);
        BatchIterator<decltype(in.trigger),TriggerIterator, TriggerBatchPtr> trigger_end(in.trigger, true);
        std::cout<<"Iters done"<<std::endl;
        {
            while (hit_iter != hit_end && trigger_iter != trigger_end) {
                auto hi = *hit_iter;
                auto ti = *trigger_iter;
                if (hi.toa()< ti.toa()) {
                    ++trigger_iter;
                    std::cout<<"T"<<std::flush;
                } else {
                    ++hit_iter;
                    std::cout<<"H"<<std::flush;
                }
            }
            std::cout<<"At one end"<<std::endl;
            while (hit_iter != hit_end)
                ++hit_iter;

            while (trigger_iter != trigger_end)
                ++trigger_iter;
        }
        std::cout<<"At boundary"<<std::endl;
        process_boundary(in.hit);
        process_boundary(in.trigger);
    }
}

public:
    const ThreadStats &thread_stats() const { return *stats; }

    Delay(HitQueue &hit, TriggerQueue &trigger, HitOutQueue &hit_out,TriggerOutQueue &trigger_out, uint16_t diff_trigger_type, uint16_t delay_trigger_type)
        : in(hit,trigger),
          hit_out(hit_out),
          trigger_out(trigger_out),
          diff_trigger_type(diff_trigger_type),
          delay_trigger_type(delay_trigger_type), trigger_pool_(BATCH_POOL_SIZE), hit_pool_(BATCH_POOL_SIZE) {
        m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
    }
};

}  // namespace fasttpx3
