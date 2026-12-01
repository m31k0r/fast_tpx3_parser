#pragma once
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Batch/Batch_Pool.hpp>
#include <fasttpx3/Utility/clock_correction.hpp>
#include <fasttpx3/Parsing/tpx3_helper.hpp>

namespace fasttpx3 {


class ParseTrigger {
    Batch_Pool<TriggerBatch> &batch_pool;
    ClockCorrection<ONE_HUNDRED_SECONDS> clock_correction_;

   public:
    TriggerBatchPtr parse(const U64BatchPtr &batch) {
        TriggerBatchPtr out_batch = batch_pool.acquire_batch_blocking();
        out_batch->sequence_number = batch->sequence_number;
        out_batch->size = 0;
        for (const auto u64 : *batch) {
            auto [type, toa] = tpx3_helper::parse_trigger(u64);
            out_batch->push_back(toa, type,0);
        }
        for (auto &toa : out_batch->toa) {
            toa = clock_correction_.clock(toa);
        }
        return out_batch;
    }

    ParseTrigger(Batch_Pool<TriggerBatch> &t_batch_pool)
        : batch_pool(t_batch_pool) {}
};

}  // namespace fasttpx3
