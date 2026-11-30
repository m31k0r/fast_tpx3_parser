#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/QueueUtility/Iterator.hpp>

namespace fasttpx3 {


Hit::Hit(HitIterator iter) : toa(iter.toa()), tot(iter.tot()), x(iter.x()), y(iter.y()), delay(iter.delay()),
                                    trigger_diff(iter.trigger_diff()), cluster_tot(iter.cluster_tot()),
                                    cluster_size(iter.cluster_size()) {
}

HitIterator HitBatch::operator[](size_t index) {
    // Return a Hit by value because the data is stored in SoA format.
    return HitIterator(this, index);
}

}  // namespace fasttpx3
