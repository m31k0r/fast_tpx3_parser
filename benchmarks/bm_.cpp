#include "../app/Camera.hpp"
#include "../app/Memory_Map.hpp"
#include "benchmark/benchmark.h"
#include "fasttpx3/Batch/Batch.hpp"
#include "fasttpx3/Batch/Batch_Pool.hpp"
#include "fasttpx3/Operations/Sink.hpp"
#include "fasttpx3/Operations/Sorter.hpp"
#include "fasttpx3/Parsing/ParseHeader.hpp"
#include "fasttpx3/Parsing/ParseHits.hpp"
#include "fasttpx3/Parsing/ParseTrigger.hpp"
#include "fasttpx3/Utility/SPSCQueue.h"

class Parser {
    fasttpx3::Batch_Pool<fasttpx3::U64ToaBatch> pool;
    Camera camera;
    fasttpx3::ParseHit<Camera> p_hit;

   public:
    void parseHeader(const auto t_header, auto& queue) {
        if (t_header.chip_nr != 1) return;
        auto batch = pool.acquire_batch_blocking();
        for (const auto* data_ptr = t_header.start; data_ptr < t_header.end;
             data_ptr = std::next(data_ptr)) {
            const uint64_t data_entry = *data_ptr;
            auto nibble = fasttpx3::to_nibble(data_entry);

            switch (nibble) {
                case fasttpx3::HIT_NIBBLE: {
                    ASSERT(batch->size <= fasttpx3::BATCH_SIZE);
                    auto [_, toa] = p_hit.parse(data_entry);
                    batch->push_back(data_entry, toa);
                    break;
                }
                case fasttpx3::TRIGGER_NIBBLE: {
                    ASSERT(batch->size <= fasttpx3::BATCH_SIZE);
                    auto [type, toa] =
                        fasttpx3::tpx3_helper::parse_trigger(data_entry);
                    batch->push_back(data_entry, toa);
                    break;
                }
                case fasttpx3::FRAME_NIBBLE: {
                    queue.push(std::move(batch));
                    queue.push(fasttpx3::Flush{});
                    batch = pool.acquire_batch_blocking();
                    break;
                }
            }
        }
        queue.push(std::move(batch));
    }
    Parser() : pool(fasttpx3::BATCH_POOL_SIZE), p_hit(camera, 1) {}
};

static void BM_new_way(benchmark::State& state) {
    Parser parser;
    MemoryMap mmap("./tpx3.tpx3");
    Camera camera;

    const size_t hits = mmap.end() - mmap.begin();
    rigtorp::SPSCQueue<fasttpx3::QueueMessage<fasttpx3::U64ToaBatchPtr>> queue(
        fasttpx3::QUEUE_SIZE);
    rigtorp::SPSCQueue<fasttpx3::QueueMessage<fasttpx3::U64ToaBatchPtr>> queue2(
        fasttpx3::QUEUE_SIZE);
    fasttpx3::Sort sorter(queue, queue2);
    sorter.start_worker();

    fasttpx3::Sink<decltype(queue), fasttpx3::U64ToaBatchPtr> sink;
    sink.start(queue2);
    for (auto _ : state) {
        const auto* running = mmap.begin();
        while (mmap.end() - running > 1) {
            const auto parsed_header =
                fasttpx3::tpx3_helper::parse_header(running);
            if (not parsed_header) break;

            const auto header = *parsed_header;
            if (header.end > mmap.end()) break;

            parser.parseHeader(header, queue);
            running = header.end;
        }
    }
    state.SetItemsProcessed(state.iterations() * hits);
}
BENCHMARK(BM_new_way);
