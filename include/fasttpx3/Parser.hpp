#pragma once
#include <libassert/assert.hpp>
#include <chrono>
#include <cstdint>
#include <utility>
#include <fasttpx3/Batch/Batch.hpp>
#include <fasttpx3/Batch/Batch_Pool.hpp>
#include <fasttpx3/Constants.hpp>
#include <fasttpx3/Operations/Delay.hpp>
#include <fasttpx3/Operations/MergeSPSC.hpp>
#include <fasttpx3/Operations/Merging_Buffer.hpp>
#include <fasttpx3/Operations/Sink.hpp>
#include <fasttpx3/Operations/Sorter.hpp>
#include <fasttpx3/Operations/Worker.hpp>
#include <fasttpx3/Parsing/ParseHeader.hpp>
#include <fasttpx3/Parsing/ParseTrigger.hpp>
#include <fasttpx3/QueueUtility/Extractor.hpp>
#include <fasttpx3/QueueUtility/Injector.hpp>
#include <fasttpx3/Utility/SPSCQueue.h>
#include <fasttpx3/Utility/helper.hpp>
#include <fasttpx3/Utility/ThreadStats.hpp>
#include <iostream>
#include <memory>

namespace fasttpx3 {


using U64SPSC = rigtorp::SPSCQueue<QueueMessage<U64BatchPtr> >;
using TriggerSPSC = rigtorp::SPSCQueue<QueueMessage<TriggerBatchPtr> >;
using HitSPSC = rigtorp::SPSCQueue<QueueMessage<HitBatchPtr> >;

using U64InjSP = Injector<U64SPSC, U64BatchPtr, Batch_Pool<U64Batch>, uint64_t>;
template<size_t N>
using U64InjSPA = Injector<std::array<U64SPSC, N>, U64BatchPtr,
    Batch_Pool<U64Batch>, uint64_t>;

template<std::size_t N>
struct Pusher {
    std::array<U64InjSP, 4> hit_inj;
    U64InjSPA<N> trigger_inj;
    size_t H_backoff = 0;
    size_t T_backoff = 0;
    size_t H_event = 0;
    size_t T_event = 0;
    uint8_t trigger_chip_nr = 0;
    ThreadStats stats{"Reader (main)"};

    void insert_hit(uint64_t data, uint8_t t_chip_nr) {
        DEBUG_ASSERT(t_chip_nr < 4);
        if (not hit_inj[t_chip_nr].try_push(data)) {
            stats.blocked.begin();
            adaptive_backoff backoff;
            do {
                backoff.pause();
                H_backoff++;
            } while (not hit_inj[t_chip_nr].try_push(data));
            stats.blocked.end();
        }
        H_event++;
    }

    void insert_trigger(uint64_t data) {
        if (not trigger_inj.try_push(data)) {
            stats.blocked.begin();
            adaptive_backoff backoff;
            do {
                backoff.pause();
                T_backoff++;
            } while (not trigger_inj.try_push(data));
            stats.blocked.end();
        }
        T_event++;
    };

    ~Pusher() {
        std::cout << "Backoff: " << H_backoff << " Hit & " << T_backoff
                << " Trigger\n";
        std::cout << "Events: " << H_event << " Hits " << T_event
                << " Trigger\n";
    }

    Pusher(std::array<U64SPSC, 4> &hit_queue,
           std::array<U64SPSC, N> &trigger_queue,
           Batch_Pool<U64Batch> &batch_pool)
        : hit_inj(make_array_l<U64InjSP>(std::make_index_sequence<4>{},
                                         [&batch_pool, &hit_queue](int i) {
                                             return U64InjSP(hit_queue[i],
                                                             batch_pool);
                                         })),
          trigger_inj(trigger_queue, batch_pool) {
    }

    void flush(uint8_t chip_nr) {
        hit_inj[chip_nr].flush();
        if (chip_nr == trigger_chip_nr) {
            trigger_inj.flush();
        }
    }
};

template<size_t Trigger_Parse_Threads>
struct BatchHandle {
public:
    Batch_Pool<U64Batch> U64batch_pool{BATCH_POOL_SIZE};
    Batch_Pool<TriggerBatch> Triggerbatch_pool{BATCH_POOL_SIZE};
    Batch_Pool<HitBatch> Hitbatch_pool{BATCH_POOL_SIZE};

    // Hits
    std::array<U64SPSC, 4> hit_queue =
            make_array<U64SPSC>(std::make_index_sequence<4>{}, QUEUE_SIZE);
    std::array<HitSPSC, 4> sorted_hit_queue =
            make_array<HitSPSC>(std::make_index_sequence<4>{}, QUEUE_SIZE);

    // Triggers
    std::array<U64SPSC, Trigger_Parse_Threads> trigger_queue =
            make_array<U64SPSC>(std::make_index_sequence<Trigger_Parse_Threads>{},
                                QUEUE_SIZE);
    std::array<TriggerSPSC, Trigger_Parse_Threads> parsed_triggers =
            make_array<TriggerSPSC>(
                std::make_index_sequence<Trigger_Parse_Threads>{}, QUEUE_SIZE);

    Pusher<Trigger_Parse_Threads> pusher;

public:
    BatchHandle() : pusher(hit_queue, trigger_queue, U64batch_pool) {
    }

    BatchHandle(const BatchHandle &) = delete;

    BatchHandle &operator=(const BatchHandle &) = delete;
};

template<size_t Trigger_Parse_Threads, typename Hit_Out_Queue, typename Trigger_Out_Queue, typename Camera>
class Parser {
    BatchHandle<Trigger_Parse_Threads> m_batch_handle;
    std::array<ParseTrigger, Trigger_Parse_Threads> m_parser =
            make_array<ParseTrigger>(
                std::make_index_sequence<Trigger_Parse_Threads>{},
                m_batch_handle.Triggerbatch_pool);

    // Main Parser
    ParseHeader<Pusher<Trigger_Parse_Threads> > header;

    // Trigger
    using Worker_t = Worker<ParseTrigger, U64SPSC, TriggerSPSC>;
    std::array<Worker_t, Trigger_Parse_Threads> m_parse_trigger =
            make_array_l<Worker_t>(
                std::make_index_sequence<Trigger_Parse_Threads>{}, [this](int i) {
                    return Worker_t{
                        m_batch_handle.Triggerbatch_pool,
                        m_batch_handle.trigger_queue[i],
                        m_batch_handle.parsed_triggers[i]
                    };
                });

    using TriggerMerger =
    SPSCs2SPSC<TriggerSPSC, Trigger_Parse_Threads, TriggerBatchPtr>;
    TriggerMerger sorted_trigger{m_batch_handle.parsed_triggers};

    // Hits
    using Sort_t = Sort<U64SPSC, HitSPSC, Camera>;
    std::array<Sort_t, 4> sort_hits;

    Merger merger{
        m_batch_handle.Hitbatch_pool,
        make_array_l<Extractor<HitSPSC, HitBatchPtr> >(
            std::make_index_sequence<4>{}, [this](size_t i) {
                return Extractor<HitSPSC, HitBatchPtr>(
                    m_batch_handle.sorted_hit_queue[i]);
            })
    };
    //Sink<TriggerMerger, TriggerBatchPtr> sink;
    //Sink<Merger, HitBatchPtr> sink_hit;
    Delay<Merger, TriggerMerger, Hit_Out_Queue, Trigger_Out_Queue> delay;

public:
    Parser(Hit_Out_Queue &hit_out_queue, Trigger_Out_Queue &trigger_out_queue, Camera &camera) : header(m_batch_handle.pusher),
                                                   sort_hits(make_array_l<Sort_t>(
                                                       std::make_index_sequence<4>{}, [this, &camera](int i) {
                                                           return Sort_t(
                                                               m_batch_handle.hit_queue[i],
                                                               m_batch_handle.sorted_hit_queue[i],
                                                               m_batch_handle.Hitbatch_pool, camera,
                                                               static_cast<uint8_t>(i));
                                                       })),
                                                   delay(merger, sorted_trigger, hit_out_queue, trigger_out_queue,
                                                          camera.diff_trigger_type,
                                                         camera.delay_trigger_type) {
        for (int i = 0; i < 4; ++i) {
            sort_hits[i].start_worker();
        }
        //sink.start(trigger_out_queue);
        //sink_hit.start(merger);
    };

    // Stats of every thread owned by the parser. The pointers stay valid for
    // the lifetime of the parser.
    std::vector<const ThreadStats *> thread_stats() const {
        std::vector<const ThreadStats *> stats{&m_batch_handle.pusher.stats};
        for (auto &s : sort_hits) stats.push_back(&s.thread_stats());
        for (auto &w : m_parse_trigger) stats.push_back(&w.thread_stats());
        stats.push_back(&delay.thread_stats());
        return stats;
    }

    void parseHeader(tpx3_helper::Header t_header) {
        header.parse_header(t_header);
    }

    void flush() {
        std::ranges::for_each(m_batch_handle.pusher.hit_inj,
                              [](auto &inj) { inj.flush(); });
        m_batch_handle.pusher.trigger_inj.flush();
    }

    void new_file(std::string file_name) {
        std::ranges::for_each(m_batch_handle.pusher.hit_inj,
                              [file_name](auto &inj) { inj.new_file(file_name); });
        m_batch_handle.pusher.trigger_inj.new_file(file_name);
    }

    void finish() {
        std::ranges::for_each(m_batch_handle.pusher.hit_inj,
                              [](auto &inj) { inj.finish(); });
        m_batch_handle.pusher.trigger_inj.finish();
    }
};

}  // namespace fasttpx3
