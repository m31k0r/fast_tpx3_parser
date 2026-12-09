#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/QueueUtility/Iterator.hpp>

namespace fasttpx3 {
    Trigger::Trigger(TriggerIterator iter): toa(iter.toa()), type(iter.type()), delay(iter.delay()) {
    }

    TriggerIterator TriggerBatch::operator[](size_t index) {
        // Return a Hit by value because the data is stored in SoA format.
        return TriggerIterator(this, index);
    }

Hit::Hit(const HitIterator iter) : toa(iter.toa()), tot(iter.tot()), x(iter.x()), y(iter.y()), delay(iter.delay()),
                                 trigger_diff(iter.trigger_diff()), cluster_tot(iter.cluster_tot()),
                                 cluster_size(iter.cluster_size()) {
}

void HitBatch::push_back(const HitIterator &iter) {
    DEBUG_ASSERT(size < BATCH_SIZE);
    toa[size] = iter.toa();
    tot[size] = iter.tot();
    x[size] = iter.x();
    y[size] = iter.y();
    delay[size] = iter.delay();
    trigger_diff[size] = iter.trigger_diff();
    cluster_tot[size] = iter.cluster_tot();
    cluster_size[size] = iter.cluster_size();
    size++;
}

HitIterator HitBatch::operator[](size_t index) {
    // Return a Hit by value because the data is stored in SoA format.
    return HitIterator(this, index);
}

}  // namespace fasttpx3
