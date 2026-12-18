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
    class QueueSync {
        rigtorp::SPSCQueue<QueueMessage<HitBatchPtr>> &hit_queue;
        rigtorp::SPSCQueue<QueueMessage<TriggerBatchPtr>> &trigger_queue;
        using HitBatch = typename HitBatchPtr::element_type;
        using OwnedHitBatchPtr = std::unique_ptr<HitBatch>;
        using TriggerBatch = typename TriggerBatchPtr::element_type;
        using OwnedTriggerBatchPtr = std::unique_ptr<TriggerBatch>;

        std::deque<OwnedTriggerBatchPtr> owned_triggers;
        std::deque<OwnedHitBatchPtr> owned_hits;

        void drain() {
            if (hit_queue.size() == 0 and trigger_queue.size() >= QUEUE_SIZE) {
                owned_triggers.emplace_back(std::make_unique<TriggerBatch>(
                    *std::get<TriggerBatchPtr>(*trigger_queue.front())));
                trigger_queue.pop();
            }
            if (trigger_queue.size() == 0 and hit_queue.size() >= QUEUE_SIZE) {
                owned_hits.emplace_back(std::make_unique<HitBatch>(
                    *std::get<HitBatchPtr>(*hit_queue.front())));
                hit_queue.pop();
            }
        }

    public:
        QueueSync(
            rigtorp::SPSCQueue<QueueMessage<HitBatchPtr>> &hits,
            rigtorp::SPSCQueue<QueueMessage<TriggerBatchPtr>> &triggers)
            : hit_queue(hits), trigger_queue(triggers) {}

        auto front_hit() {
            drain();
            if (!owned_hits.empty())
                return owned_hits.front().get();

            return std::get<HitBatchPtr>(*hit_queue.front()).get();
        }

        auto front_trigger() {
            drain();
            if (!owned_triggers.empty())
                return owned_triggers.front().get();

            return std::get<TriggerBatchPtr>(*trigger_queue.front()).get();
        }

        void pop_hit() {
            if (!owned_hits.empty())
                owned_hits.pop_front();
            else
                hit_queue.pop();
        }

        void pop_trigger() {
            if (!owned_triggers.empty())
                owned_triggers.pop_front();
            else
                trigger_queue.pop();
        }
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
            while (true) {
                if (queue.front()) {
                    if (std::holds_alternative<BatchPtr>(*queue.front())) {
                        batch_ptr = std::move(std::get<BatchPtr>(*queue.front()));
                        queue.pop();
                        idx = 0;
                        std::cout<<"Processing new batch "<<batch_ptr.get()<<std::endl;
                        return;
                    }
                    else {
                        std::cout<<"Processing Boundary"<<std::endl;
                        boundary = true;
                        return;
                    }
                }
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

    QueueSync &in;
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
            std::cout<<"EoS";
        }
        if (std::holds_alternative<Flush>(fr)) {
            std::cout<<"F";
        }
        if (std::holds_alternative<NewFile>(fr)) {
            std::cout<<"N";
        }
        queue.pop();
    }
void run(std::stop_token stop_token) {
    bool stop_trigger = false;
    bool stop_hit = false;
    while (not stop_token.stop_requested()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        BatchIterator<HitQueue, HitIterator, HitBatchPtr> hit_iter(hit_in, false);
        BatchIterator<TriggerQueue, TriggerIterator, TriggerBatchPtr> trigger_iter(trigger_in, false);

        BatchIterator<HitQueue, HitIterator, HitBatchPtr> hit_end(hit_in, true);
        BatchIterator<TriggerQueue,TriggerIterator, TriggerBatchPtr> trigger_end(trigger_in, true);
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
        process_boundary(hit_in);
        process_boundary(trigger_in);
    }
}

public:
    const ThreadStats &thread_stats() const { return *stats; }

    Delay(HitQueue &hit, TriggerQueue &trigger, HitOutQueue &hit_out,TriggerOutQueue &trigger_out, uint16_t diff_trigger_type, uint16_t delay_trigger_type)
        : hit_in(hit),
          trigger_in(trigger),
          hit_out(hit_out),
          trigger_out(trigger_out),
          diff_trigger_type(diff_trigger_type),
          delay_trigger_type(delay_trigger_type), trigger_pool_(BATCH_POOL_SIZE), hit_pool_(BATCH_POOL_SIZE) {
        m_thread = std::jthread([this](std::stop_token stop) { run(stop); });
    }
};

}  // namespace fasttpx3
