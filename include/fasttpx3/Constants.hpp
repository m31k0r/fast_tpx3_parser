#pragma once

#include <cstddef>
#include <new>

namespace fasttpx3 {


constexpr size_t BATCH_SIZE =
    std::hardware_constructive_interference_size / 16 * 256 * 8;
constexpr size_t BATCH_POOL_SIZE = 32 * 32;
constexpr size_t QUEUE_SIZE = 64;

}  // namespace fasttpx3
