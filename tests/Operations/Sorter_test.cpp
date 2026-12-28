#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>
#include <vector>

#include <fasttpx3/Operations/Sorter.hpp>

using namespace fasttpx3;

namespace {
template <typename Queue>
auto wait_for_message(Queue& queue) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    auto* message = queue.front();
    while (not message && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
        message = queue.front();
    }
    return message;
}

void push_batch(InQueue& input, Batch_Pool<U64ToaBatch>& pool,
                const std::vector<uint64_t>& values, uint64_t& next_id) {
    auto batch = pool.acquire_batch_blocking();
    for (auto value : values) batch->push_back(next_id++, value);
    input.push(std::move(batch));
}

std::vector<uint64_t> take_batch(OutQueue& output,
                                 std::vector<std::pair<uint64_t, uint64_t>>& hits) {
    auto* message = wait_for_message(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<U64ToaBatchPtr>(*message));
    auto& batch = std::get<U64ToaBatchPtr>(*message);
    std::vector<uint64_t> values;
    for (const auto& hit : *batch) {
        values.push_back(hit.toa);
        hits.emplace_back(hit.data, hit.toa);
    }
    output.pop();
    return values;
}

template <typename Boundary>
void take_boundary(OutQueue& output) {
    auto* message = wait_for_message(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<Boundary>(*message));
    output.pop();
}

std::vector<uint64_t> descending(size_t count, uint64_t offset = 0) {
    std::vector<uint64_t> values;
    for (size_t i = count; i > 0; --i) values.push_back(offset + i);
    return values;
}
}  // namespace

TEST_CASE("Sorter merges batches of varying sizes", "[Sorter]") {
    std::vector<std::vector<uint64_t>> batches;
    SECTION("single partial batch") { batches = {{3, 1, 2}}; }
    SECTION("full then partial") { batches = {descending(BATCH_SIZE), {3, 1}}; }
    SECTION("partial then full") { batches = {{3, 1}, descending(BATCH_SIZE)}; }
    SECTION("partial, full, then partial") {
        batches = {{4, 2, 4}, descending(BATCH_SIZE), {3, 3}};
    }
    SECTION("repeated partial batches") {
        batches = {{9, 2, 5}, {6}, {8, 1, 4, 7, 3}, {}};
    }
    SECTION("full batches") {
        batches = {descending(BATCH_SIZE), descending(BATCH_SIZE, 2)};
    }

    Batch_Pool<U64ToaBatch> input_pool(batches.size());
    InQueue input(batches.size() + 1);
    OutQueue output(batches.size() + 1);
    Sort sorter(input, output);
    uint64_t next_id = 0;
    for (const auto& batch : batches) push_batch(input, input_pool, batch, next_id);
    input.push(EndOfStream{});
    sorter.start_worker();

    std::vector<uint64_t> retained;
    std::vector<std::pair<uint64_t, uint64_t>> hits;
    for (auto batch : batches) {
        if (batch.empty()) continue;
        std::sort(batch.begin(), batch.end());
        if (retained.empty()) {
            retained = std::move(batch);
            continue;
        }
        std::vector<uint64_t> merged;
        std::merge(batch.begin(), batch.end(), retained.begin(), retained.end(),
                   std::back_inserter(merged));
        auto actual = take_batch(output, hits);
        REQUIRE(actual == std::vector<uint64_t>(merged.begin(),
                                                merged.begin() + batch.size()));
        retained.assign(merged.begin() + batch.size(), merged.end());
    }
    REQUIRE(take_batch(output, hits) == retained);
    take_boundary<EndOfStream>(output);
    std::sort(hits.begin(), hits.end());
    std::vector<std::pair<uint64_t, uint64_t>> expected;
    for (const auto& batch : batches)
        for (auto value : batch) expected.emplace_back(expected.size(), value);
    REQUIRE(hits == expected);
}

TEST_CASE("Sorter flushes partial buffers at stream boundaries", "[Sorter]") {
    Batch_Pool<U64ToaBatch> input_pool(3);
    InQueue input(7);
    OutQueue output(7);
    Sort sorter(input, output);
    uint64_t next_id = 0;
    push_batch(input, input_pool, {2, 1}, next_id);
    input.push(Flush{});
    push_batch(input, input_pool, {5, 3, 4}, next_id);
    input.push(NewFile{"next"});
    push_batch(input, input_pool, {7}, next_id);
    input.push(EndOfStream{});
    sorter.start_worker();

    std::vector<std::pair<uint64_t, uint64_t>> hits;
    REQUIRE(take_batch(output, hits) == std::vector<uint64_t>{1, 2});
    take_boundary<Flush>(output);
    REQUIRE(take_batch(output, hits) == std::vector<uint64_t>{3, 4, 5});
    auto* message = wait_for_message(output);
    REQUIRE(message);
    REQUIRE(std::holds_alternative<NewFile>(*message));
    REQUIRE(std::get<NewFile>(*message).filename == "next");
    output.pop();
    REQUIRE(take_batch(output, hits) == std::vector<uint64_t>{7});
    take_boundary<EndOfStream>(output);
}

TEST_CASE("Sorter forwards boundaries with an empty buffer", "[Sorter]") {
    Batch_Pool<U64ToaBatch> input_pool(1);
    InQueue input(4);
    OutQueue output(4);
    Sort sorter(input, output);
    uint64_t next_id = 0;
    push_batch(input, input_pool, {}, next_id);
    input.push(Flush{});
    input.push(NewFile{"next"});
    input.push(EndOfStream{});
    sorter.start_worker();

    take_boundary<Flush>(output);
    take_boundary<NewFile>(output);
    take_boundary<EndOfStream>(output);
}
