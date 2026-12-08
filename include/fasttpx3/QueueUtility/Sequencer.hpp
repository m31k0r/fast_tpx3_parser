#pragma once
#include <cstdint>

namespace fasttpx3 {

template<typename Batch>
struct Sequencer {
    uint64_t sequence_number = 0;

    void operator()(Batch &batch) {
        batch->sequence_number = sequence_number;
        sequence_number++;
    }
    [[nodiscard]] auto get_sequence_number() const -> uint64_t {
        return sequence_number;
    }
};

}  // namespace fasttpx3
