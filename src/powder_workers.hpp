#pragma once

#include <array>
#include <barrier>
#include <semaphore>
#include <thread>

namespace boarder {

// Private renderer pool: one presenter and three workers. Borrow it only on
// the calling thread, and only for work large enough to benefit.
class PowderWorkers {
    static constexpr unsigned participants = 4;

    class Worker {
        std::binary_semaphore ready_{0}, done_{0};
        void* job_ = nullptr;
        void (*run_)(void*, unsigned, unsigned, unsigned) = nullptr;
        unsigned begin_, end_, index_;
        std::jthread thread_{[this] {
            for (;;) {
                ready_.acquire();
                if (!run_) return;
                run_(job_, begin_, end_, index_);
                done_.release();
            }
        }};

    public:
        ~Worker() {
            run_ = nullptr;
            ready_.release();
        }

        template<class F>
        void start(F& fn, unsigned begin, unsigned end, unsigned index) {
            job_ = &fn;
            run_ = [](void* job, unsigned first, unsigned last, unsigned worker) {
                (*static_cast<F*>(job))(first, last, worker);
            };
            begin_ = begin;
            end_ = end;
            index_ = index;
            ready_.release();
        }

        void join() { done_.acquire(); }
    };

    std::array<Worker, participants - 1> workers_;
    std::barrier<> between_passes_{participants};

    PowderWorkers() = default;

public:
    static PowderWorkers* acquire() {
        static const bool available = std::thread::hardware_concurrency() >= participants;
        if (!available) return nullptr;
        thread_local PowderWorkers pool;
        return &pool;
    }

    // Indices 0 through 3 own consecutive ranges, possibly empty. The caller
    // handles index 0 and waits for all callbacks; callbacks must not throw
    // or dispatch recursively.
    template<class F>
    void for_ranges(unsigned count, F fn) {
        const auto boundary = [count](unsigned i) {
            return count / participants * i + count % participants * i / participants;
        };
        for (unsigned i = 1; i < participants; ++i)
            workers_[i - 1].start(fn, boundary(i), boundary(i + 1), i);
        fn(0, boundary(1), 0);
        for (auto& worker : workers_) worker.join();
    }

    template<class F>
    void for_passes(unsigned count, F fn) {
        for_ranges(count, [&](unsigned first, unsigned end, unsigned) {
            fn(first, end, [&] { between_passes_.arrive_and_wait(); });
        });
    }
};

} // namespace boarder
