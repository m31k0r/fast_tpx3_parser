#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <memory>
#include <mutex>
#include <ostream>
#include <sstream>
#include <algorithm>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <fasttpx3/Utility/AdaptivBackoff.hpp>

namespace fasttpx3 {

// Per-thread time accounting. A thread is either waiting for input (starved),
// waiting for output space (blocked), or working (the remainder).
// The thread with the highest busy share is the bottleneck.
struct ThreadStats {
    using clock = std::chrono::steady_clock;

    // One accumulating wait state; `since` is non-zero while the wait is
    // ongoing so that a thread stuck waiting is still reported as such.
    struct Wait {
        std::atomic<int64_t> total_ns{0};
        std::atomic<int64_t> since_ns{0};

        void begin() { since_ns.store(now_ns(), std::memory_order_relaxed); }
        void end() {
            const auto since = since_ns.exchange(0, std::memory_order_relaxed);
            if (since != 0)
                total_ns.fetch_add(now_ns() - since, std::memory_order_relaxed);
        }
        int64_t total() const {
            const auto since = since_ns.load(std::memory_order_relaxed);
            return total_ns.load(std::memory_order_relaxed) +
                   (since != 0 ? now_ns() - since : 0);
        }
    };

    std::string name;
    Wait idle;     // waiting for input
    Wait blocked;  // waiting for output space
    std::atomic<uint64_t> batches{0};

    explicit ThreadStats(std::string t_name) : name(std::move(t_name)) {}

    static int64_t now_ns() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   clock::now().time_since_epoch())
                   .count() + 1;
    }
};

// Spin until the queue accepts the message. Time spent waiting is charged to
// `stats` as "blocked". Returns false if a stop was requested first.
template <class Queue, class Message>
bool push_blocking(Queue &queue, Message &&message, const std::stop_token &stop,
                   ThreadStats &stats) {
    if (queue.try_push(std::forward<Message>(message))) return true;
    stats.blocked.begin();
    adaptive_backoff backoff;
    bool pushed = false;
    while (not (pushed = queue.try_push(std::forward<Message>(message)))) {
        backoff.pause();
        if (stop.stop_requested()) break;
    }
    stats.blocked.end();
    return pushed;
}

// Tracks time spent spinning on an empty input queue.
class IdleTimer {
    ThreadStats &stats_;
    bool waiting_ = false;

public:
    explicit IdleTimer(ThreadStats &stats) : stats_(stats) {}

    void empty() {
        if (waiting_) return;
        waiting_ = true;
        stats_.idle.begin();
    }
    void got_message() {
        if (not waiting_) return;
        waiting_ = false;
        stats_.idle.end();
    }
};

// Prints one table per interval while running and a final one on destruction.
class ThreadReporter {
    struct Snapshot {
        int64_t idle = 0, blocked = 0;
        uint64_t batches = 0;
    };

    std::vector<const ThreadStats *> stats_;
    std::vector<Snapshot> last_;
    std::ostream &out_;
    ThreadStats::clock::time_point last_time_ = ThreadStats::clock::now();
    std::jthread thread_;

    void report() {
        const auto now = ThreadStats::clock::now();
        const auto wall = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              now - last_time_)
                              .count();
        last_time_ = now;
        if (wall < 50'000'000) return;

        std::ostringstream os;
        os << "\n[thread load, last " << std::fixed << std::setprecision(2)
           << wall / 1e9 << "s]\n"
           << std::left << std::setw(14) << "thread" << std::right
           << std::setw(8) << "busy%" << std::setw(10) << "starved%"
           << std::setw(10) << "blocked%" << std::setw(10) << "batches\n";
        const ThreadStats *worst = nullptr;
        double worst_busy = -1;
        for (size_t i = 0; i < stats_.size(); ++i) {
            const auto &s = *stats_[i];
            const Snapshot cur{s.idle.total(), s.blocked.total(),
                               s.batches.load(std::memory_order_relaxed)};
            const double idle = 100.0 * (cur.idle - last_[i].idle) / wall;
            const double blocked =
                100.0 * (cur.blocked - last_[i].blocked) / wall;
            const double busy = std::max(0.0, 100.0 - idle - blocked);
            os << std::left << std::setw(14) << s.name << std::right
               << std::setw(8) << std::setprecision(1) << busy
               << std::setw(10) << idle << std::setw(10) << blocked
               << std::setw(9) << (cur.batches - last_[i].batches) << '\n';
            if (busy > worst_busy) {
                worst_busy = busy;
                worst = &s;
            }
            last_[i] = cur;
        }
        if (worst) os << "bottleneck: " << worst->name << '\n';
        out_ << os.str() << std::flush;
    }

public:
    ThreadReporter(std::vector<const ThreadStats *> stats, std::ostream &out,
                   std::chrono::milliseconds interval =
                       std::chrono::milliseconds(1000))
        : stats_(std::move(stats)), last_(stats_.size()), out_(out) {
        for (size_t i = 0; i < stats_.size(); ++i) {
            last_[i] = {stats_[i]->idle.total(), stats_[i]->blocked.total(),
                        stats_[i]->batches.load(std::memory_order_relaxed)};
        }
        last_time_ = ThreadStats::clock::now();
        thread_ = std::jthread([this, interval](std::stop_token stop) {
            pthread_setname_np(pthread_self(), "Reporter");
            while (not stop.stop_requested()) {
                const auto deadline = ThreadStats::clock::now() + interval;
                while (ThreadStats::clock::now() < deadline) {
                    if (stop.stop_requested()) return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                report();
            }
        });
    }

    ~ThreadReporter() {
        thread_.request_stop();
        if (thread_.joinable()) thread_.join();
        report();
    }
};

}  // namespace fasttpx3
