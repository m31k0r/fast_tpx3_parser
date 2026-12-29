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
#include "fasttpx3/Utility/helper.hpp"
#include "fasttpx3/Utility/SPSCQueue.h"

using namespace fasttpx3;
class Parser {
    Batch_Pool<U64ToaBatch> pool;
    Camera camera;
    ParseHit<Camera> p_hit;

   public:
    void parseHeader(const auto t_header, auto& queues) {
        auto batch = pool.acquire_batch_blocking();
        auto &queue = queues[t_header.chip_nr];
        for (const auto* data_ptr = t_header.start; data_ptr < t_header.end;
             data_ptr = std::next(data_ptr)) {
            const uint64_t data_entry = *data_ptr;
            auto nibble = to_nibble(data_entry);

            switch (nibble) {
                case HIT_NIBBLE: {
                    ASSERT(batch->size <= BATCH_SIZE);
                    auto [_, toa] = p_hit.parse(data_entry);
                    batch->push_back(data_entry, toa);
                    break;
                }
                case TRIGGER_NIBBLE: {
                    ASSERT(batch->size <= BATCH_SIZE);
                    auto [type, toa] =
                        tpx3_helper::parse_trigger(data_entry);
                    batch->push_back(data_entry, toa);
                    break;
                }
                case FRAME_NIBBLE: {
                    queue.push(std::move(batch));
                    queue.push(Flush{});
                    batch = pool.acquire_batch_blocking();
                    break;
                }
                default:
                    break;
            }
        }
        queue.push(std::move(batch));
    }
    Parser() : pool(BATCH_POOL_SIZE), p_hit(camera, 1) {}
};

static void BM_new_way(benchmark::State& state) {
    Parser parser;
    MemoryMap mmap("./tpx3.tpx3");
    Camera camera;

    const size_t hits = mmap.end() - mmap.begin();
    using U64ToaQueue = rigtorp::SPSCQueue<QueueMessage<U64ToaBatchPtr>>;
    auto queues =
        make_array<U64ToaQueue>(std::make_index_sequence<4>{}, QUEUE_SIZE);
    auto queues2 =
        make_array<U64ToaQueue>(std::make_index_sequence<4>{}, QUEUE_SIZE);
    auto sorter = make_array_l<Sort>(std::make_index_sequence<4>{},[&queues, &queues2](auto i){return Sort(queues[i],queues2[i]);});
    for (auto &sort : sorter) {
        sort.start_worker();
    }
    std::array<Sink<U64ToaQueue, U64ToaBatchPtr>, 4> sinks;
    for (int i = 0; i < 4; i++) {
        sinks[i].start(queues2[i]);
    }

    for (auto _ : state) {
        const auto* running = mmap.begin();
        while (mmap.end() - running > 1) {
            const auto parsed_header =
                fasttpx3::tpx3_helper::parse_header(running);
            if (not parsed_header) break;

            const auto header = *parsed_header;
            if (header.end > mmap.end()) break;

            parser.parseHeader(header, queues);
            running = header.end;
        }
    }
    state.SetItemsProcessed(state.iterations() * hits);
}
BENCHMARK(BM_new_way);
