#pragma once
#include <libassert/assert.hpp>
#include <cstddef>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Constants.hpp>

namespace fasttpx3 {


class HitIterator {
    HitBatch *batch;
    size_t idx;


    void assert_iterator() {
        DEBUG_ASSERT(batch);
        DEBUG_ASSERT(idx < BATCH_SIZE);
    }

   public:
    explicit operator bool() const noexcept { return batch != nullptr; }

    HitIterator(HitBatch *batch, size_t idx) : batch(batch), idx(idx) {}

    [[nodiscard]] auto toa() const { return batch->toa[idx]; }
    [[nodiscard]] auto tot() const { return batch->tot[idx]; }
    [[nodiscard]] auto x() const {return batch->x[idx]; }
    [[nodiscard]] auto y() const {return batch->y[idx]; }
    [[nodiscard]] auto delay() const {return batch->delay[idx]; }
    [[nodiscard]] auto trigger_diff() const {return batch->trigger_diff[idx]; }
    [[nodiscard]] auto cluster_size() const {return batch->cluster_size[idx]; }
    [[nodiscard]] auto cluster_tot() const {return batch->cluster_tot[idx]; }

    void toa(auto tot) { batch->toa[idx] = tot; }
    void tot(auto tot) { batch->tot[idx] = tot; }
    void x(auto x) { batch->x[idx] = x; }
    void y(auto y) { batch->y[idx] = y; }
    void delay(auto delay) { batch->delay[idx] = delay; }
    void trigger_diff(auto trigger_diff) { batch->trigger_diff[idx] = trigger_diff; }
    void cluster_size(auto cluster_size) {
        batch->cluster_size[idx] = cluster_size;
    }
    void cluster_tot(auto cluster_tot) {batch->cluster_tot[idx] = cluster_tot; }
};
class TriggerIterator {
    TriggerBatch *batch;
    size_t idx;

   public:
    explicit operator bool() const noexcept { return batch != nullptr; }

    void delay(uint64_t t_delay){batch->delay[idx] = t_delay; };
    void type(uint16_t type) { batch->type[idx] = type; }
    void toa(uint64_t toa) { batch->toa[idx] = toa; }

    TriggerIterator(TriggerBatch *batch, size_t idx) : batch(batch), idx(idx) {}

    [[nodiscard]] auto toa() const { return batch->toa[idx]; }
    [[nodiscard]] auto type() const { return batch->type[idx]; }
    [[nodiscard]] auto delay() const { return batch->delay[idx]; }
};

struct U64Iterator {
    const uint64_t *ptr = nullptr;

    U64Iterator(const U64Batch *batch, size_t idx) {
        if (batch) {
            ptr = &batch->data[idx];
        }
    }
    uint64_t operator*() const {
        DEBUG_ASSERT(ptr);
        return *ptr;
    }
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

}  // namespace fasttpx3
