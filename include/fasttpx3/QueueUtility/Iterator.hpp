#pragma once
#include <libassert/assert.hpp>
#include <cstddef>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Constants.hpp>

namespace fasttpx3 {


class HitIterator {
    HitBatch *batch;
    size_t idx;


    void assert_iterator() const {
        DEBUG_ASSERT(batch);
        DEBUG_ASSERT(idx < BATCH_SIZE);
    }

   public:
    explicit operator bool() const noexcept { return batch != nullptr; }

    HitIterator(HitBatch *batch, size_t idx) : batch(batch), idx(idx) {}

    [[nodiscard]] auto toa() const {assert_iterator(); return batch->toa[idx]; }
    [[nodiscard]] auto tot() const {assert_iterator(); return batch->tot[idx]; }
    [[nodiscard]] auto x() const {assert_iterator();return batch->x[idx]; }
    [[nodiscard]] auto y() const {assert_iterator();return batch->y[idx]; }
    [[nodiscard]] auto delay() const {assert_iterator();return batch->delay[idx]; }
    [[nodiscard]] auto trigger_diff() const {assert_iterator();return batch->trigger_diff[idx]; }
    [[nodiscard]] auto cluster_size() const {assert_iterator();return batch->cluster_size[idx]; }
    [[nodiscard]] auto cluster_tot() const {assert_iterator();return batch->cluster_tot[idx]; }

    void toa(auto tot) { assert_iterator();batch->toa[idx] = tot; }
    void tot(auto tot) {assert_iterator(); batch->tot[idx] = tot; }
    void x(auto x) { assert_iterator();batch->x[idx] = x; }
    void y(auto y) {assert_iterator();batch->y[idx] = y; }
    void delay(auto delay) { assert_iterator();batch->delay[idx] = delay; }
    void trigger_diff(auto trigger_diff) {assert_iterator(); batch->trigger_diff[idx] = trigger_diff; }
    void cluster_size(auto cluster_size) {assert_iterator();
        batch->cluster_size[idx] = cluster_size;
    }
    void cluster_tot(auto cluster_tot) {assert_iterator();batch->cluster_tot[idx] = cluster_tot; }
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
