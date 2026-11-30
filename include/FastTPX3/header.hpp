#pragma once

#include <Batch/Batch.hpp>
#include <Batch/Batch_Pool.hpp>
#include <Parser.hpp>
#include <Parsing/tpx3_helper.hpp>

namespace FastTPX3 {

using ::Batch_Pool;
using ::Hit;
using ::HitBatch;
using ::HitBatchPtr;
using ::TriggerBatch;
using ::TriggerBatchPtr;
using ::U64Batch;
using ::U64BatchPtr;

namespace tpx3_helper = ::tpx3_helper;

template <std::size_t Trigger_Parse_Threads, typename OUT_QUEUE,
          typename CameraType>
using Parser = ::Parser<Trigger_Parse_Threads, OUT_QUEUE, CameraType>;

}  // namespace FastTPX3
