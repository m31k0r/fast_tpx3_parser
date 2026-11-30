#include <catch2/catch_test_macros.hpp>

#include <array>

#include <fasttpx3/Parsing/tpx3_helper.hpp>

using namespace fasttpx3;

namespace {
uint64_t make_hit_word(uint16_t pixel_address, uint16_t toa = 20,
                       uint16_t tot = 511, uint8_t f_toa = 3,
                       uint16_t spidr = 1) {
    return (uint64_t{HIT_NIBBLE} << 60) | (uint64_t{pixel_address} << 44) |
           (uint64_t{toa} << 30) | (uint64_t{tot} << 20) |
           (uint64_t{f_toa} << 16) | spidr;
}

uint16_t make_pixel_address(uint16_t dcol, uint16_t spix, uint8_t pixel) {
    return static_cast<uint16_t>((dcol << 8) | (spix << 1) | pixel);
}
}  // namespace

