#include <fasttpx3/Batch/Batch_Pool.hpp>
#include <cstdint>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Utility/SPSCQueue.h>
#include "catch2/catch_all.hpp"

using namespace fasttpx3;

TEST_CASE("Pop and release with a batch pool") {
    constexpr auto bp_size = 32;
    Batch_Pool<U64Batch> batch_pool(bp_size);
    std::vector<U64BatchPtr> batches;
    for (int i = 0; i < bp_size; ++i) {
        U64BatchPtr batch = batch_pool.acquire_batch_blocking();
        batches.push_back(std::move(batch));
    }
    REQUIRE(batch_pool.available_batches() == 0);
    while (not batches.empty()) {
        batches.pop_back();
    }
    REQUIRE(batch_pool.available_batches() == bp_size);
}

TEST_CASE("Deletion order") {
    constexpr auto bp_size = 32;
    Batch_Pool<U64Batch> batch_pool(bp_size);
    auto batch = batch_pool.acquire_batch_blocking();
    batch = batch_pool.acquire_batch_blocking();
    REQUIRE(batch_pool.available_batches() == 31);
}

