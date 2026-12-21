#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

#include <fasttpx3/Operations/Delay.hpp>
#include <fasttpx3/QueueUtility/QueueConcepts.hpp>

using namespace fasttpx3;

namespace {
using HitQueue = rigtorp::SPSCQueue<QueueMessage<HitBatchPtr>>;
using TriggerQueue = rigtorp::SPSCQueue<QueueMessage<TriggerBatchPtr>>;
using Sync = QueueSync<HitQueue, TriggerQueue>;

static_assert(SCQueueable<Sync::HitAdaptor, QueueMessage<HitBatchPtr>>);
static_assert(SCQueueable<Sync::TriggerAdaptor, QueueMessage<TriggerBatchPtr>>);
}

TEST_CASE("QueueSync spills hits in order and releases pooled batches", "[QueueSync]") {
    Batch_Pool<HitBatch> pool(1);
    HitQueue hits(1);
    TriggerQueue triggers(1);
    HitBatchPtr saved;
    {
        Sync sync(hits, triggers);
        auto batch = pool.acquire_batch_blocking();
        batch->push_back({10, 2, 3, 4});
        batch->sequence_number = 42;
        hits.push(std::move(batch));
        REQUIRE_FALSE(sync.trigger.front());
        REQUIRE(pool.available_batches() == 1);
        REQUIRE(hits.empty());

        batch = pool.acquire_batch_blocking();
        batch->push_back({20, 0, 0, 0});
        hits.push(std::move(batch));
        REQUIRE_FALSE(sync.trigger.front());
        REQUIRE(pool.available_batches() == 1);
        hits.push(NewFile{"next.tpx3"});
        REQUIRE_FALSE(sync.trigger.front());
        hits.push(Flush{});
        REQUIRE_FALSE(sync.trigger.front());
        hits.push(EndOfStream{});

        auto *message = sync.hit.front();
        REQUIRE(message);
        REQUIRE(std::get<HitBatchPtr>(*message)->toa[0] == 10);
        REQUIRE(std::get<HitBatchPtr>(*message)->sequence_number == 42);
        saved = std::move(std::get<HitBatchPtr>(*message));
        sync.hit.pop();
        REQUIRE(std::get<HitBatchPtr>(*sync.hit.front())->toa[0] == 20);
        sync.hit.pop();
        REQUIRE(std::get<NewFile>(*sync.hit.front()).filename == "next.tpx3");
        sync.hit.pop();
        REQUIRE(std::holds_alternative<Flush>(*sync.hit.front()));
        sync.hit.pop();
        REQUIRE(std::holds_alternative<EndOfStream>(*sync.hit.front()));
        sync.hit.pop();
        REQUIRE_FALSE(sync.hit.front());
    }
    REQUIRE(saved->toa[0] == 10);
}

TEST_CASE("QueueSync spills triggers without invalidating exposed fronts", "[QueueSync]") {
    Batch_Pool<TriggerBatch> pool(1);
    HitQueue hits(1);
    TriggerQueue triggers(1);
    Sync sync(hits, triggers);
    auto batch = pool.acquire_batch_blocking();
    batch->push_back(123, 7, 9);
    triggers.push(std::move(batch));

    auto *exposed = sync.trigger.front();
    REQUIRE(exposed);
    triggers.push(NewFile{"pinned.tpx3"});
    REQUIRE_FALSE(sync.hit.front());
    REQUIRE(sync.trigger.front() == exposed);
    REQUIRE(triggers.empty());
    REQUIRE(pool.available_batches() == 0);
    sync.trigger.pop();
    REQUIRE(pool.available_batches() == 1);
    REQUIRE(std::get<NewFile>(*sync.trigger.front()).filename == "pinned.tpx3");
    sync.trigger.pop();

    batch = pool.acquire_batch_blocking();
    batch->push_back(456, 8, 10);
    triggers.push(std::move(batch));
    REQUIRE_FALSE(sync.hit.front());
    REQUIRE(pool.available_batches() == 1);
    triggers.push(NewFile{"triggers.tpx3"});
    REQUIRE_FALSE(sync.hit.front());
    triggers.push(Flush{});
    REQUIRE_FALSE(sync.hit.front());
    triggers.push(EndOfStream{});

    auto *message = sync.trigger.front();
    REQUIRE(message);
    REQUIRE(std::get<TriggerBatchPtr>(*message)->toa[0] == 456);
    REQUIRE(std::get<TriggerBatchPtr>(*message)->type[0] == 8);
    REQUIRE(std::get<TriggerBatchPtr>(*message)->delay[0] == 10);
    sync.trigger.pop();
    REQUIRE(std::get<NewFile>(*sync.trigger.front()).filename == "triggers.tpx3");
    sync.trigger.pop();
    REQUIRE(std::holds_alternative<Flush>(*sync.trigger.front()));
    sync.trigger.pop();
    REQUIRE(std::holds_alternative<EndOfStream>(*sync.trigger.front()));
    sync.trigger.pop();
    REQUIRE_FALSE(sync.trigger.front());
}

TEST_CASE("QueueSync lets a blocked producer reach the other stream", "[QueueSync]") {
    Batch_Pool<HitBatch> pool(1);
    HitQueue hits(1);
    TriggerQueue triggers(1);
    Sync sync(hits, triggers);
    std::jthread producer([&](std::stop_token stop) {
        for (uint64_t i = 0; i < 3; ++i) {
            while (pool.available_batches() == 0) {
                if (stop.stop_requested()) return;
                std::this_thread::yield();
            }
            auto batch = pool.acquire_batch_blocking();
            batch->push_back({i, 0, 0, 0});
            QueueMessage<HitBatchPtr> message(std::move(batch));
            while (not hits.try_push(std::move(message))) {
                if (stop.stop_requested()) return;
                std::this_thread::yield();
            }
        }
        triggers.push(EndOfStream{});
    });

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::seconds(5);
    auto *trigger = sync.trigger.front();
    while (not trigger && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        trigger = sync.trigger.front();
    }
    producer.request_stop();
    producer.join();
    REQUIRE(trigger);
    REQUIRE(std::holds_alternative<EndOfStream>(*trigger));
    sync.trigger.pop();
    for (uint64_t i = 0; i < 3; ++i) {
        auto *message = sync.hit.front();
        REQUIRE(message);
        REQUIRE(std::get<HitBatchPtr>(*message)->toa[0] == i);
        sync.hit.pop();
    }
}
