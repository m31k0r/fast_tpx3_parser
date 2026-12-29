#pragma once
#include <array>
#include <cstdint>
#include <iostream>
#include <libassert/assert.hpp>
#include <new>

#include <fasttpx3/Batch/Batch_Pool.hpp>
#include <fasttpx3/Constants.hpp>
#include <fasttpx3/Parsing/tpx3_helper.hpp>


namespace fasttpx3 {


struct alignas(std::hardware_destructive_interference_size) U64Batch {
    std::array<uint64_t, BATCH_SIZE> data{};
    size_t size{0};
    size_t sequence_number{0};

    auto cbegin() const { return data.cbegin(); }
    auto cend() const { return data.cbegin() + size; }
    auto begin() const { return data.begin(); }
    auto end() const { return data.begin() + size; }
    auto begin() { return data.begin(); }
    auto end() { return data.begin() + size; }

    void push_back(uint64_t t_data) {
        DEBUG_ASSERT(size <= BATCH_SIZE);
        data[size] = t_data;
        size++;
    }
};

    struct alignas(std::hardware_destructive_interference_size) U64ToaBatch {
        struct U64Toa {
            uint64_t data{};
            uint64_t toa{};
        };
        std::array<U64Toa, BATCH_SIZE> data{};
        size_t size{0};
        size_t sequence_number{0};

        [[nodiscard]] auto cbegin() const { return data.cbegin(); }
        [[nodiscard]] auto cend() const { return data.cbegin() + size; }
        [[nodiscard]] auto begin() const { return data.begin(); }
        [[nodiscard]] auto end() const { return data.begin() + size; }
        [[nodiscard]] auto begin() { return data.begin(); }
        [[nodiscard]] auto end() { return data.begin() + size; }

        void push_back(uint64_t t_data, uint64_t t_toa) {
            DEBUG_ASSERT(size <= BATCH_SIZE);
            data[size].data = t_data;
            data[size].toa = t_toa;
            size++;
        }
    };


    class TriggerIterator;

    struct Trigger {
        uint64_t toa;
        uint16_t type;
        uint32_t delay;
        uint32_t trigger_diff;

        Trigger(TriggerIterator iter);
        friend std::ostream &operator<<(std::ostream &os, const Trigger &t) {
            return os << t.toa << ',' << t.type << ',' << t.delay << ',' << t.trigger_diff;
        }
        Trigger(uint64_t toa, uint16_t type, uint32_t delay=0, uint32_t trigger_diff=0):toa(toa),type(type),delay(delay),trigger_diff(trigger_diff) {}
    };

struct alignas(std::hardware_destructive_interference_size) TriggerBatch {
    std::array<uint64_t, BATCH_SIZE> toa{};
    std::array<uint8_t, BATCH_SIZE> type{};
    std::array<uint32_t, BATCH_SIZE> delay{};
    size_t size{0};
    size_t sequence_number{0};

    void push_back(uint64_t t_toa, uint8_t t_type, uint32_t t_delay=0) {
        DEBUG_ASSERT(size < BATCH_SIZE);
        toa[size] = t_toa;
        type[size] = t_type;
        delay[size] = t_delay;
        size++;
    }
    void push_back(const Trigger &trigger) {
        DEBUG_ASSERT(size < BATCH_SIZE);
        toa[size] = trigger.toa;
        type[size] = trigger.type;
        delay[size] = trigger.delay;
        size++;
    }
    TriggerIterator operator[](size_t index) ;

};

class HitIterator;

struct Hit {
    uint64_t toa;
    uint16_t tot;
    uint16_t x;
    uint16_t y;
    uint32_t delay = 0;
    uint32_t trigger_diff = 0;

    uint16_t cluster_tot = 0;
    uint16_t cluster_size = 1;

    explicit Hit(HitIterator iter);

    friend std::ostream &operator<<(std::ostream &os, const Hit &hit) {
        return os << hit.toa << ',' << hit.tot << ',' << hit.x << ',' << hit.y
               << ',' << hit.delay << ',' << hit.trigger_diff << ',' << hit.cluster_tot << ',' << hit.cluster_size;
    }
    Hit(uint64_t toa, uint16_t tot, uint16_t x, uint16_t y,
        uint32_t delay = 0, uint32_t trigger_diff = 0,
        uint16_t cluster_tot = 0, uint16_t cluster_size = 1)
        : toa(toa),
          tot(tot),
          x(x),
          y(y),
          delay(delay),
          trigger_diff(trigger_diff),
          cluster_tot(cluster_tot),
          cluster_size(cluster_size) {}
};

struct alignas(std::hardware_destructive_interference_size) HitBatch {
    std::array<uint64_t, BATCH_SIZE> toa{};
    std::array<uint16_t, BATCH_SIZE> tot{};
    std::array<uint16_t, BATCH_SIZE> x{};
    std::array<uint16_t, BATCH_SIZE> y{};

    std::array<uint32_t, BATCH_SIZE> delay{};
    std::array<uint32_t, BATCH_SIZE> trigger_diff{};

    std::array<uint16_t, BATCH_SIZE> cluster_tot{};
    std::array<uint16_t, BATCH_SIZE> cluster_size{};

    size_t size{0};
    size_t sequence_number{0};

    void push_back(const Hit &hit) {
        DEBUG_ASSERT(size <= BATCH_SIZE);
        toa[size] = hit.toa;
        tot[size] = hit.tot;
        x[size] = hit.x;
        y[size] = hit.y;
        delay[size] = hit.delay;
        trigger_diff[size] = hit.trigger_diff;
        cluster_tot[size] = hit.cluster_tot;
        cluster_size[size] = hit.cluster_size;
        size++;
    }
    void push_back(const HitIterator &iter);

    HitIterator operator[](size_t index);
};

using U64BatchPtr = typename Batch_Pool<U64Batch>::BatchPtr;
    using U64ToaBatchPtr = typename Batch_Pool<U64ToaBatch>::BatchPtr;
using TriggerBatchPtr = typename Batch_Pool<TriggerBatch>::BatchPtr;
using HitBatchPtr = typename Batch_Pool<HitBatch>::BatchPtr;

}  // namespace fasttpx3
