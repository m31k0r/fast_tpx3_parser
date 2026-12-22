cmake_minimum_required(VERSION 3.25)

project(MyProject
        VERSION 1.0.0
        LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------

find_package(libassert REQUIRED)

# ---------------------------------------------------------------------------
# Library
# ---------------------------------------------------------------------------

add_library(fasttpx3 STATIC
        src/Parsing/tpx3_helper.cpp
        src/Utility/AdaptivBackoff.cpp
        src/Batch/Batch.cpp
)

add_library(fasttpx3::fasttpx3 ALIAS fasttpx3)

target_include_directories(fasttpx3
        PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

set_property(TARGET fasttpx3 PROPERTY COMPILE_WARNING_AS_ERROR ON)

target_compile_features(fasttpx3 PUBLIC cxx_std_20)
target_compile_options(fasttpx3 PRIVATE -mcx16
        -march=native
        -Wno-interference-size
        -Wno-deprecated-declarations
        -Wall
        -Wpedantic
)

# add_compile_options(-fsanitize=address)
# add_link_options(-fsanitize=address)

target_link_libraries(fasttpx3
        PUBLIC
        atomic
        libassert::assert
)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
option(ENABLE_TESTS "Enable tests" OFF)
if (ENABLE_TESTS)
    message(STATUS "Tests enabled")
    enable_testing()

    find_package(Catch2 3 REQUIRED)

    add_executable(unit_tests
            tests/Batch/Batch_Pool_test.cpp
            tests/QueueUtility/Extractor_test.cpp
            tests/QueueUtility/Injector_test.cpp
            tests/QueueUtility/Sequencer_test.cpp
            tests/Batch/Batch_test.cpp
            tests/Operations/Sink_test.cpp
            tests/Operations/QueueSync_test.cpp
            tests/Parsing/ParseHeader_test.cpp
            tests/Parsing/ParseHits_test.cpp
            tests/Parsing/ParseTrigger_test.cpp
            tests/Parsing/tpx3_helper_test.cpp
            tests/QueueUtility/Iterator_test.cpp
            tests/Utility/AdaptivBackoff_test.cpp
            tests/Memory_Map_test.cpp
            tests/Utility/bits_test.cpp
            tests/Utility/helper_test.cpp
            tests/Utility/optional_test.cpp
            tests/Utility/clock_correction_test.cpp
            tests/Operations/Sorter_test.cpp
            tests/Operations/Worker_test.cpp
            tests/Operations/Pipeline_test.cpp
            tests/Parser_test.cpp

            tests/Camera_test.cpp
            tests/Rotation_test.cpp
            app/Rotation.cpp
            app/Memory_Map.cpp
            tests/test_helper.hpp
    )
    target_include_directories(unit_tests PRIVATE app)
    target_link_libraries(unit_tests
            PRIVATE
            fasttpx3
            Catch2::Catch2WithMain
    )

    include(CTest)
    include(Catch)

    catch_discover_tests(unit_tests)

endif ()

# ---------------------------------------------------------------------------
# Benchmarks
# ---------------------------------------------------------------------------
option(ENABLE_BENCHMARKS "Enable benchmarks" OFF)
if (ENABLE_BENCHMARKS)
    find_package(benchmark REQUIRED)
    message(STATUS "Benchmarks enabled")
    add_executable(benchmarks
            benchmarks/benchmark.cpp
            benchmarks/bm_clock_correction.cpp
            benchmarks/bm_delay.cpp
            benchmarks/bm_merger.cpp
            benchmarks/bm_parser.cpp
            benchmarks/bm_parse_trigger.cpp
            benchmarks/bm_sorter.cpp
            benchmarks/bm_sink.cpp
            benchmarks/bm_worker.cpp
    )

    target_link_libraries(benchmarks
            PRIVATE
            fasttpx3
            benchmark::benchmark
    )
endif ()

add_executable(main app/main.cpp app/Rotation.cpp app/Memory_Map.cpp)

target_include_directories(main PRIVATE app)
target_link_libraries(main
        PRIVATE
        fasttpx3
)
