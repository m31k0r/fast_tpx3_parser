#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <thread>
#include <variant>

#include "Camera.hpp"
#include <fasttpx3/Operations/Delay.hpp>
#include <fasttpx3/Operations/MergeSPSC.hpp>
#include <fasttpx3/Operations/Merging_Buffer.hpp>
#include <fasttpx3/Operations/Sorter.hpp>
#include <fasttpx3/Operations/Worker.hpp>
#include <fasttpx3/Utility/helper.hpp>

using namespace fasttpx3;

namespace {
template <typename Queue>
auto wait_front(Queue& queue) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    auto* message = queue.front();
    while (not message && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        message = queue.front();
    }
    return message;
}

using HitQueue = rigtorp::SPSCQueue<QueueMessage<HitBatchPtr>>;
using TriggerQueue = rigtorp::SPSCQueue<QueueMessage<TriggerBatchPtr>>;

void drain_triggers_to_eof(TriggerQueue& queue) {
    while (true) {
        auto* message = wait_front(queue);
        REQUIRE(message);
        const bool done = std::holds_alternative<EndOfStream>(*message);
        queue.pop();
        if (done) return;
    }
}

struct TestTriggerWork {
    Batch_Pool<TriggerBatch>& pool;
    TriggerBatchPtr parse(U64BatchPtr input) {
        auto output = pool.acquire_batch_blocking();
        output->sequence_number = input->sequence_number;
        for (auto value : *input) output->push_back(value, 15, 0);
        return output;
    }
};
}  // namespace

TEST_CASE("Extractor preserves EOF after buffered partial batches", "[EOF]") {
    Batch_Pool<HitBatch> pool(2);
    HitQueue queue(3);
    Extractor<HitQueue, HitBatchPtr> extractor(queue);
    auto first = pool.acquire_batch_blocking();
    first->push_back({10, 0, 0, 0});
    queue.push(std::move(first));
    auto second = pool.acquire_batch_blocking();
    second->push_back({20, 0, 0, 0});
    queue.push(std::move(second));
    queue.push(EndOfStream{});
    extractor.drain();
    REQUIRE(extractor.front().toa() == 10);
    extractor.pop();
    REQUIRE(extractor.front().toa() == 20);
    REQUIRE(extractor.boundary() == QueueBoundary::None);
    extractor.pop();
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::EndOfStream);
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::EndOfStream);
}

TEST_CASE("Extractor preserves file boundaries between batches", "[NewFile]") {
    Batch_Pool<HitBatch> pool(2);
    HitQueue queue(3);
    Extractor<HitQueue, HitBatchPtr> extractor(queue);

    auto first = pool.acquire_batch_blocking();
    first->push_back({10, 0, 0, 0});
    queue.push(std::move(first));
    queue.push(NewFile{"next.tpx3"});
    auto second = pool.acquire_batch_blocking();
    second->push_back({20, 0, 0, 0});
    queue.push(std::move(second));

    extractor.drain();
    REQUIRE(extractor.front().toa() == 10);
    extractor.pop();
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::NewFile);
    REQUIRE(extractor.file_message().filename == "next.tpx3");
    extractor.consume_boundary();
    REQUIRE(extractor.boundary() == QueueBoundary::None);
    REQUIRE(extractor.front().toa() == 20);
}

TEST_CASE("Extractor preserves explicit flush boundaries", "[Flush]") {
    Batch_Pool<HitBatch> pool(2);
    HitQueue queue(2);
    Extractor<HitQueue, HitBatchPtr> extractor(queue);

    auto batch = pool.acquire_batch_blocking();
    batch->push_back({10, 0, 0, 0});
    queue.push(std::move(batch));
    queue.push(Flush{});

    REQUIRE(extractor.front().toa() == 10);
    extractor.pop();
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::Flush);
    extractor.consume_boundary();
    REQUIRE(extractor.boundary() == QueueBoundary::None);
}

TEST_CASE("Extractor handles consecutive buffered boundaries", "[Flush][NewFile][EOF]") {
    Batch_Pool<HitBatch> pool(1);
    HitQueue queue(3);
    Extractor<HitQueue, HitBatchPtr> extractor(queue);

    queue.push(Flush{});
    queue.push(NewFile{"next.tpx3"});
    queue.push(EndOfStream{});
    extractor.drain();
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::Flush);
    extractor.drain();
    extractor.consume_boundary();
    extractor.drain();
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::NewFile);
    REQUIRE(extractor.file_message().filename == "next.tpx3");
    extractor.consume_boundary();
    REQUIRE_FALSE(extractor.front());
    REQUIRE(extractor.boundary() == QueueBoundary::EndOfStream);
}

TEST_CASE("Trigger merger waits for every input and preserves sequence",
          "[EOF]") {
    Batch_Pool<TriggerBatch> pool(3);
    auto queues =
        make_array<TriggerQueue>(std::make_index_sequence<3>{}, size_t{3});
    SPSCs2SPSC<TriggerQueue, 3, TriggerBatchPtr> merger(queues);
    auto first = pool.acquire_batch_blocking();
    first->sequence_number = 0;
    first->push_back(10, 15, 0);
    queues[0].push(std::move(first));
    queues[0].push(EndOfStream{});
    queues[2].push(EndOfStream{});
    REQUIRE(merger.front());
    REQUIRE(std::get<TriggerBatchPtr>(*merger.front())->toa[0] == 10);
    merger.pop();
    REQUIRE_FALSE(merger.front());
    auto second = pool.acquire_batch_blocking();
    second->sequence_number = 1;
    second->push_back(20, 15,0 );
    queues[1].push(std::move(second));
    queues[1].push(EndOfStream{});
    REQUIRE(merger.front());
    REQUIRE(std::get<TriggerBatchPtr>(*merger.front())->toa[0] == 20);
    merger.pop();
    REQUIRE(merger.front());
    REQUIRE(std::holds_alternative<EndOfStream>(*merger.front()));
    merger.pop();
    REQUIRE_FALSE(merger.front());
}

TEST_CASE("Trigger merger forwards new-file boundaries and continues sequence",
          "[NewFile]") {
    Batch_Pool<TriggerBatch> pool(2);
    auto queues =
        make_array<TriggerQueue>(std::make_index_sequence<2>{}, size_t{4});
    SPSCs2SPSC<TriggerQueue, 2, TriggerBatchPtr> merger(queues);

    auto first = pool.acquire_batch_blocking();
    first->sequence_number = 0;
    first->push_back(10, 15,0);
    queues[0].push(std::move(first));
    queues[0].push(NewFile{"next.tpx3"});
    auto second = pool.acquire_batch_blocking();
    second->sequence_number = 1;
    second->push_back(20, 15,0);
    queues[1].push(std::move(second));
    queues[1].push(NewFile{"next.tpx3"});

    REQUIRE(merger.front());
    REQUIRE(std::get<TriggerBatchPtr>(*merger.front())->sequence_number == 0);
    merger.pop();
    REQUIRE(merger.front());
    REQUIRE(std::get<TriggerBatchPtr>(*merger.front())->sequence_number == 1);
    merger.pop();
    REQUIRE(merger.front());
    REQUIRE(std::get<NewFile>(*merger.front()).filename == "next.tpx3");
    merger.pop();

    auto third = pool.acquire_batch_blocking();
    third->sequence_number = 2;
    third->push_back(30, 15,0);
    queues[0].push(std::move(third));
    REQUIRE(merger.front());
    REQUIRE(std::get<TriggerBatchPtr>(*merger.front())->sequence_number == 2);
}

TEST_CASE("Trigger merger forwards boundaries without waiting for every input",
          "[Flush]") {
    auto queues =
        make_array<TriggerQueue>(std::make_index_sequence<2>{}, size_t{2});
    SPSCs2SPSC<TriggerQueue, 2, TriggerBatchPtr> merger(queues);
    queues[0].push(Flush{});
    REQUIRE(merger.front());
    REQUIRE(std::holds_alternative<Flush>(*merger.front()));
    merger.pop();
    REQUIRE_FALSE(merger.front());
}

TEST_CASE("Flush travels through hit and trigger mergers and delay", "[Flush]") {
    Batch_Pool<HitBatch> pool(4);
    auto hit_queues =
        make_array<HitQueue>(std::make_index_sequence<4>{}, size_t{2});
    auto trigger_queues =
        make_array<TriggerQueue>(std::make_index_sequence<1>{}, size_t{2});
    HitQueue output(2);
    TriggerQueue output_trigger(2);
    Merger hit_merger(
        pool, make_array_l<Extractor<HitQueue, HitBatchPtr>>(
                  std::make_index_sequence<4>{}, [&hit_queues](size_t i) {
                      return Extractor<HitQueue, HitBatchPtr>(hit_queues[i]);
                  }));
    SPSCs2SPSC<TriggerQueue, 1, TriggerBatchPtr> trigger_merger(
        trigger_queues);
    for (auto& queue : hit_queues) queue.push(Flush{});
    trigger_queues[0].push(Flush{});
    Camera camera;
    {
        Delay<Merger, decltype(trigger_merger), HitQueue, TriggerQueue> delay(
            hit_merger, trigger_merger, output, output_trigger,
            camera.diff_trigger_type, camera.delay_trigger_type);
        auto* message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<Flush>(*message));
        output.pop();
    }
}

TEST_CASE("Hit merger waits for all inputs and emits its final batch",
          "[EOF]") {
    Batch_Pool<HitBatch> pool(8);
    auto queues =
        make_array<HitQueue>(std::make_index_sequence<4>{}, size_t{3});
    Merger merger(pool,
                  make_array_l<Extractor<HitQueue, HitBatchPtr>>(
                      std::make_index_sequence<4>{}, [&queues](size_t i) {
                          return Extractor<HitQueue, HitBatchPtr>(queues[i]);
                      }));
    auto hit = pool.acquire_batch_blocking();
    hit->push_back({10, 0, 0, 0});
    queues[0].push(std::move(hit));
    queues[0].push(EndOfStream{});
    queues[1].push(EndOfStream{});
    queues[2].push(EndOfStream{});
    REQUIRE_FALSE(merger.front());
    auto later = pool.acquire_batch_blocking();
    later->push_back({20, 0, 0, 0});
    queues[3].push(std::move(later));
    queues[3].push(EndOfStream{});
    auto* message = merger.front();
    REQUIRE(message);
    auto& batch = std::get<HitBatchPtr>(*message);
    REQUIRE(batch->size == 2);
    REQUIRE(batch->toa[0] == 10);
    REQUIRE(batch->toa[1] == 20);
    merger.pop();
    REQUIRE(merger.front());
    REQUIRE(std::holds_alternative<EndOfStream>(*merger.front()));
    merger.pop();
    REQUIRE_FALSE(merger.front());
}

TEST_CASE("Hit merger emits EOF after empty or exactly full input", "[EOF]") {
    for (bool full : {false, true}) {
        Batch_Pool<HitBatch> pool(4);
        auto queues =
            make_array<HitQueue>(std::make_index_sequence<4>{}, size_t{2});
        Merger merger(
            pool, make_array_l<Extractor<HitQueue, HitBatchPtr>>(
                      std::make_index_sequence<4>{}, [&queues](size_t i) {
                          return Extractor<HitQueue, HitBatchPtr>(queues[i]);
                      }));
        if (full) {
            auto batch = pool.acquire_batch_blocking();
            for (size_t i = 0; i < BATCH_SIZE; ++i) {
                batch->push_back({i, 0, 0, 0});
            }
            queues[0].push(std::move(batch));
        }
        for (auto& queue : queues) queue.push(EndOfStream{});
        if (full) {
            REQUIRE(merger.front());
            REQUIRE(std::get<HitBatchPtr>(*merger.front())->size == BATCH_SIZE);
            merger.pop();
        }
        REQUIRE(merger.front());
        REQUIRE(std::holds_alternative<EndOfStream>(*merger.front()));
        merger.pop();
        REQUIRE_FALSE(merger.front());
    }
}
/*
TEST_CASE("Delay flushes hits after trigger EOF and then emits EOF", "[EOF]") {
    Batch_Pool<HitBatch> pool(4);
    Batch_Pool<TriggerBatch> trigger_pool(1);
    HitQueue hits(2);
    TriggerQueue triggers(2);
    HitQueue output(2);
    TriggerQueue output_triggers(2);
    Camera camera_;
    auto hit = pool.acquire_batch_blocking();
    hit->push_back({100, 1, 2, 3});
    hit->push_back({200, 1, 2, 3});
    hits.push(std::move(hit));
    hits.push(EndOfStream{});
    auto trigger = trigger_pool.acquire_batch_blocking();
    trigger->push_back(50, 15,0);
    triggers.push(std::move(trigger));
    triggers.push(EndOfStream{});
    {
        Delay<HitQueue, TriggerQueue, HitQueue, TriggerQueue> delay(
            hits, triggers, output, output_triggers, camera_.diff_trigger_type,
            camera_.delay_trigger_type);
        auto* message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<HitBatchPtr>(*message));
        auto& batch = std::get<HitBatchPtr>(*message);
        CHECK(batch->size == 2);
        CHECK(batch->toa[0] == 100);
        CHECK(batch->toa[1] == 200);
        CHECK(batch->delay[0] == 50);
        CHECK(batch->delay[1] == 150);
        output.pop();
        message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<EndOfStream>(*message));
        output.pop();
    }
}
*/
TEST_CASE("Delay processes hits without triggers", "[EOF]") {
    Batch_Pool<HitBatch> pool(3);
    HitQueue hits(2);
    TriggerQueue triggers(1);
    HitQueue output(2);
    TriggerQueue output_triggers(2);
    Camera camera_;
    auto hit = pool.acquire_batch_blocking();
    hit->push_back({42, 0, 0, 0});
    hits.push(std::move(hit));
    hits.push(EndOfStream{});
    triggers.push(EndOfStream{});
    Delay<HitQueue, TriggerQueue, HitQueue, TriggerQueue> delay(
        hits, triggers, output, output_triggers, camera_.diff_trigger_type,
        camera_.delay_trigger_type);
    auto* message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<HitBatchPtr>(*message));
    REQUIRE(std::get<HitBatchPtr>(*message)->delay[0] == 0);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();
}

TEST_CASE("Delay keeps trailing trigger state across flush", "[Delay][Flush]") {
    Batch_Pool<HitBatch> hit_pool(1);
    Batch_Pool<TriggerBatch> trigger_pool(2);
    HitQueue hits(4);
    TriggerQueue triggers(4);
    HitQueue output(4);
    TriggerQueue output_triggers(4);
    Camera camera;

    hits.push(Flush{});
    auto hit = hit_pool.acquire_batch_blocking();
    hit->push_back({50, 0, 0, 0});
    hits.push(std::move(hit));
    hits.push(EndOfStream{});

    auto first = trigger_pool.acquire_batch_blocking();
    first->push_back(100, camera.delay_trigger_type);
    first->push_back(120, camera.diff_trigger_type);
    triggers.push(std::move(first));
    triggers.push(Flush{});
    auto second = trigger_pool.acquire_batch_blocking();
    second->push_back(200, camera.delay_trigger_type);
    triggers.push(std::move(second));
    triggers.push(EndOfStream{});

    Delay<HitQueue, TriggerQueue, HitQueue, TriggerQueue> delay(
        hits, triggers, output, output_triggers, camera.diff_trigger_type,
        camera.delay_trigger_type);
    auto* message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<Flush>(*message));
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    auto& batch = std::get<HitBatchPtr>(*message);
    REQUIRE(batch->size == 1);
    CHECK(batch->delay[0] == 50);
    CHECK(batch->trigger_diff[0] == 20);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();

    auto* trigger_message = wait_front(output_triggers);
    REQUIRE(trigger_message);
    auto& trigger_batch = std::get<TriggerBatchPtr>(*trigger_message);
    REQUIRE(trigger_batch->size == 2);
    CHECK(trigger_batch->delay[0] == 0);
    CHECK(trigger_batch->delay[1] == 0);
    output_triggers.pop();
    drain_triggers_to_eof(output_triggers);
}

TEST_CASE("Delay finalizes unmatched hits at flush", "[Delay][Flush]") {
    Batch_Pool<HitBatch> hit_pool(2);
    Batch_Pool<TriggerBatch> trigger_pool(2);
    HitQueue hits(4);
    TriggerQueue triggers(4);
    HitQueue output(4);
    TriggerQueue output_triggers(4);
    Camera camera;

    auto first_hit = hit_pool.acquire_batch_blocking();
    first_hit->push_back({200, 0, 0, 0});
    hits.push(std::move(first_hit));
    hits.push(Flush{});
    auto second_hit = hit_pool.acquire_batch_blocking();
    second_hit->push_back({250, 0, 0, 0});
    hits.push(std::move(second_hit));
    hits.push(EndOfStream{});

    auto first_trigger = trigger_pool.acquire_batch_blocking();
    first_trigger->push_back(100, camera.delay_trigger_type);
    first_trigger->push_back(120, camera.diff_trigger_type);
    triggers.push(std::move(first_trigger));
    triggers.push(Flush{});
    auto second_trigger = trigger_pool.acquire_batch_blocking();
    second_trigger->push_back(300, camera.delay_trigger_type);
    triggers.push(std::move(second_trigger));
    triggers.push(EndOfStream{});

    Delay<HitQueue, TriggerQueue, HitQueue, TriggerQueue> delay(
        hits, triggers, output, output_triggers, camera.diff_trigger_type,
        camera.delay_trigger_type);
    auto* message = wait_front(output);
    REQUIRE(message);
    auto& first = std::get<HitBatchPtr>(*message);
    REQUIRE(first->size == 1);
    CHECK(first->delay[0] == 0);
    CHECK(first->trigger_diff[0] == 0);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<Flush>(*message));
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    auto& second = std::get<HitBatchPtr>(*message);
    REQUIRE(second->size == 1);
    CHECK(second->delay[0] == 50);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();
    drain_triggers_to_eof(output_triggers);
}

TEST_CASE("Delay matches a hit at time zero", "[Delay][EOF]") {
    Batch_Pool<HitBatch> hit_pool(1);
    Batch_Pool<TriggerBatch> trigger_pool(1);
    HitQueue hits(2);
    TriggerQueue triggers(2);
    HitQueue output(2);
    TriggerQueue output_triggers(2);
    Camera camera;
    auto hit = hit_pool.acquire_batch_blocking();
    hit->push_back({0, 0, 0, 0});
    hits.push(std::move(hit));
    hits.push(EndOfStream{});
    auto trigger = trigger_pool.acquire_batch_blocking();
    trigger->push_back(100, camera.delay_trigger_type);
    triggers.push(std::move(trigger));
    triggers.push(EndOfStream{});

    Delay<HitQueue, TriggerQueue, HitQueue, TriggerQueue> delay(
        hits, triggers, output, output_triggers, camera.diff_trigger_type,
        camera.delay_trigger_type);
    auto* message = wait_front(output);
    REQUIRE(message);
    CHECK(std::get<HitBatchPtr>(*message)->delay[0] == 100);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();
    drain_triggers_to_eof(output_triggers);
}

TEST_CASE("Delay resets trailing trigger state at a new file", "[Delay][NewFile]") {
    Batch_Pool<HitBatch> hit_pool(1);
    Batch_Pool<TriggerBatch> trigger_pool(2);
    HitQueue hits(3);
    TriggerQueue triggers(4);
    HitQueue output(3);
    TriggerQueue output_triggers(4);
    Camera camera;
    hits.push(NewFile{"next.tpx3"});
    auto hit = hit_pool.acquire_batch_blocking();
    hit->push_back({50, 0, 0, 0});
    hits.push(std::move(hit));
    hits.push(EndOfStream{});
    auto first = trigger_pool.acquire_batch_blocking();
    first->push_back(100, camera.delay_trigger_type);
    triggers.push(std::move(first));
    triggers.push(NewFile{"next.tpx3"});
    auto second = trigger_pool.acquire_batch_blocking();
    second->push_back(200, camera.delay_trigger_type);
    triggers.push(std::move(second));
    triggers.push(EndOfStream{});

    Delay<HitQueue, TriggerQueue, HitQueue, TriggerQueue> delay(
        hits, triggers, output, output_triggers, camera.diff_trigger_type,
        camera.delay_trigger_type);
    auto* message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<NewFile>(*message));
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    CHECK(std::get<HitBatchPtr>(*message)->delay[0] == 150);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();
    drain_triggers_to_eof(output_triggers);
}

TEST_CASE("New-file boundaries travel through hit merge and delay",
          "[NewFile]") {
    Batch_Pool<HitBatch> pool(8);
    auto hits =
        make_array<HitQueue>(std::make_index_sequence<4>{}, size_t{4});
    TriggerQueue triggers(2);
    HitQueue output(4);
    TriggerQueue output_triggers(4);
    auto first = pool.acquire_batch_blocking();
    first->push_back({10, 1, 2, 3});
    hits[0].push(std::move(first));
    hits[0].push(NewFile{"next.tpx3"});
    auto second = pool.acquire_batch_blocking();
    second->push_back({20, 4, 5, 6});
    hits[0].push(std::move(second));
    hits[0].push(EndOfStream{});
    for (size_t i = 1; i < hits.size(); ++i) {
        hits[i].push(NewFile{"next.tpx3"});
        hits[i].push(EndOfStream{});
    }

    Merger hit_merger(
        pool, make_array_l<Extractor<HitQueue, HitBatchPtr>>(
                  std::make_index_sequence<4>{}, [&hits](size_t i) {
                      return Extractor<HitQueue, HitBatchPtr>(hits[i]);
                  }));
    triggers.push(NewFile{"next.tpx3"});
    triggers.push(EndOfStream{});
    Camera camera;
    {
        Delay<Merger, TriggerQueue, HitQueue, TriggerQueue> delay(
            hit_merger, triggers, output, output_triggers, camera.diff_trigger_type,
            camera.delay_trigger_type);
        auto* message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<HitBatchPtr>(*message));
        REQUIRE(std::get<HitBatchPtr>(*message)->toa[0] == 10);
        output.pop();
        message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<NewFile>(*message));
        REQUIRE(std::get<NewFile>(*message).filename == "next.tpx3");
        output.pop();
        message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<HitBatchPtr>(*message));
        REQUIRE(std::get<HitBatchPtr>(*message)->toa[0] == 20);
        output.pop();
        message = wait_front(output);
        REQUIRE(message);
        REQUIRE(std::holds_alternative<EndOfStream>(*message));
        output.pop();
    }
}

TEST_CASE("Sorter emits a retained full batch before EOF", "[EOF]") {
    using RawQueue = rigtorp::SPSCQueue<QueueMessage<U64BatchPtr>>;
    Batch_Pool<U64Batch> raw_pool(1);
    Batch_Pool<HitBatch> hit_pool(1);
    RawQueue input(2);
    HitQueue output(2);
    Camera camera;
    auto sorter = std::make_unique<Sort<RawQueue, HitQueue, Camera>>(
        input, output, hit_pool, camera);
    auto raw = raw_pool.acquire_batch_blocking();
    for (size_t i = 0; i < BATCH_SIZE; ++i) raw->push_back(0);
    input.push(std::move(raw));
    input.push(EndOfStream{});
    sorter->start_worker();
    auto* message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::get<HitBatchPtr>(*message)->size == BATCH_SIZE);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();
}

TEST_CASE("Sorter flushes its retained batch before forwarding flush",
          "[Flush]") {
    using RawQueue = rigtorp::SPSCQueue<QueueMessage<U64BatchPtr>>;
    Batch_Pool<U64Batch> raw_pool(1);
    Batch_Pool<HitBatch> hit_pool(1);
    RawQueue input(2);
    HitQueue output(2);
    Camera camera;
    auto sorter = std::make_unique<Sort<RawQueue, HitQueue, Camera>>(
        input, output, hit_pool, camera);
    auto raw = raw_pool.acquire_batch_blocking();
    for (size_t i = 0; i < BATCH_SIZE; ++i) raw->push_back(0);
    input.push(std::move(raw));
    input.push(Flush{});
    sorter->start_worker();

    auto* message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::get<HitBatchPtr>(*message)->size == BATCH_SIZE);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<Flush>(*message));
    output.pop();
}
/*
TEST_CASE("EOF travels through the complete pipeline", "[EOF]") {
    using RawQueue = rigtorp::SPSCQueue<QueueMessage<U64BatchPtr>>;
    Batch_Pool<U64Batch> raw_pool(4);
    Batch_Pool<HitBatch> hit_pool(12);
    Batch_Pool<TriggerBatch> trigger_pool(2);
    auto raw_hits =
        make_array<RawQueue>(std::make_index_sequence<4>{}, size_t{2});
    auto sorted =
        make_array<HitQueue>(std::make_index_sequence<4>{}, size_t{2});
    auto raw_triggers =
        make_array<RawQueue>(std::make_index_sequence<1>{}, size_t{2});
    auto parsed =
        make_array<TriggerQueue>(std::make_index_sequence<1>{}, size_t{2});
    HitQueue output(2);
    TriggerQueue output_triggers(2);
    Camera camera;
    Merger hit_merger(
        hit_pool, make_array_l<Extractor<HitQueue, HitBatchPtr>>(
                      std::make_index_sequence<4>{}, [&sorted](size_t i) {
                          return Extractor<HitQueue, HitBatchPtr>(sorted[i]);
                      }));
    SPSCs2SPSC<TriggerQueue, 1, TriggerBatchPtr> trigger_merger(parsed);
    std::array<std::unique_ptr<Sort<RawQueue, HitQueue, Camera>>, 4> sorters;
    for (size_t i = 0; i < 4; ++i) {
        sorters[i] = std::make_unique<Sort<RawQueue, HitQueue, Camera>>(
            raw_hits[i], sorted[i], hit_pool, camera, static_cast<uint8_t>(i));
        if (i < 2) {
            auto batch = raw_pool.acquire_batch_blocking();
            batch->push_back(i + 1);
            raw_hits[i].push(std::move(batch));
        }
        raw_hits[i].push(EndOfStream{});
        sorters[i]->start_worker();
    }
    auto trigger = raw_pool.acquire_batch_blocking();
    trigger->sequence_number = 0;
    trigger->push_back(0);
    raw_triggers[0].push(std::move(trigger));
    raw_triggers[0].push(EndOfStream{});
    Worker<TestTriggerWork, RawQueue, TriggerQueue> worker(
        TestTriggerWork{trigger_pool}, raw_triggers[0], parsed[0]);
    Delay<Merger, decltype(trigger_merger), HitQueue, TriggerQueue> delay(
        hit_merger, trigger_merger, output, output_triggers, camera.diff_trigger_type,
        camera.delay_trigger_type);
    auto* message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<HitBatchPtr>(*message));
    auto& batch = std::get<HitBatchPtr>(*message);
    REQUIRE(batch->size == 2);
    REQUIRE(batch->toa[0] <= batch->toa[1]);
    output.pop();
    message = wait_front(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<EndOfStream>(*message));
    output.pop();
}
*/