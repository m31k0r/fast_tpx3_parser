#pragma once
#include <iostream>
#include <iterator>
#include <fasttpx3/Parsing/tpx3_helper.hpp>

namespace fasttpx3 {


template <typename Pusher>
class ParseHeader {
    Pusher &m_pusher;

   public:
    void parse_header(tpx3_helper::Header t_header) {
        for (const auto *data_ptr = t_header.start; data_ptr < t_header.end;
             data_ptr = std::next(data_ptr)) {
            const uint64_t data_entry = *data_ptr;
            auto nibble = to_nibble(data_entry);

            switch (nibble) {
                case HIT_NIBBLE: {
                    m_pusher.insert_hit(data_entry, t_header.chip_nr);
                    break;
                }
                case TRIGGER_NIBBLE: {
                    m_pusher.insert_trigger(data_entry);
                    break;
                }
                case FRAME_NIBBLE: {
                }
                default:
                    m_pusher.flush();
                    break;
            }
        }
    };
    ParseHeader(Pusher &batch_handle) : m_pusher(batch_handle) {}
};

}  // namespace fasttpx3
