#pragma once
#include "fasttpx3/Batch/Batch.hpp"
#include "fasttpx3/Batch/Batch_Pool.hpp"

template <typename InQueue>
void hit_stream(InQueue& in_queue, size_t num_batches) {
    fasttpx3::Batch_Pool<fasttpx3::HitBatchPtr> batch_pool(num_batches);

    uint64_t toa = 0;

    for (size_t i = 0; i < num_batches; ++i) {
        auto batch = batch_pool.get_batch();

        for (size_t j = 0; j < BATCH_SIZE; ++j) {
            fasttpx3::Hit hit{};

            hit.toa = toa++;
            hit.tot = std::rand() % 1000;
            hit.x = std::rand() % 256;
            hit.y = std::rand() % 256;
            hit.delay = std::rand() % 100;
            hit.trigger_diff = std::rand() % 1000;
            hit.cluster_tot = std::rand() % 5000;
            hit.cluster_size = std::rand() % 10 + 1;

            batch->push_back(hit);
        }

        in_queue.push(std::move(batch));
    }
}