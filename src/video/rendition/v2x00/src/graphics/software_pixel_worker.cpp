/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: host execution of otherwise independent triangle scanlines.
 */
#include "software_pixel_worker.h"
#include "rdv2x/seed_rom.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

struct rdv_pixel_lane {
    std::mutex lock;
    std::condition_variable ready;
    std::condition_variable complete;
    std::atomic<rdv_pixel_work> work{nullptr};
    void *context = nullptr;
    unsigned begin = 0, end = 0;
    bool stopping = false;
    std::thread thread;

    rdv_pixel_lane() : thread([this] { loop(); }) {}

    ~rdv_pixel_lane() {
        {
            std::lock_guard<std::mutex> guard(lock);
            stopping = true;
        }
        ready.notify_one();
        thread.join();
    }

    void submit(rdv_pixel_work fn, void *arg, unsigned first, unsigned last) {
        {
            std::lock_guard<std::mutex> guard(lock);
            context = arg;
            begin = first;
            end = last;
            work.store(fn, std::memory_order_relaxed);
        }
        ready.notify_one();
    }

    bool idle() const {
        return !work.load(std::memory_order_acquire);
    }

    void wait() {
        if (idle())
            return;
        std::unique_lock<std::mutex> guard(lock);
        complete.wait(guard, [this] { return !work.load(std::memory_order_relaxed); });
    }

    void loop() {
        std::unique_lock<std::mutex> guard(lock);
        for (;;) {
            ready.wait(guard, [this] { return work.load(std::memory_order_relaxed) || stopping; });
            if (stopping)
                return;
            const auto render = work.load(std::memory_order_relaxed);
            guard.unlock();
            render(context, begin, end);
            guard.lock();
            work.store(nullptr, std::memory_order_release);
            complete.notify_one();
        }
    }
};

struct rdv_pixel_worker {
    std::unique_ptr<rdv_pixel_render_scratch, decltype(&rdv_pixel_render_scratch_destroy)> scratch;
    rdv_pixel_lane primary;
    std::unique_ptr<rdv_pixel_lane> secondary;
    const uint32_t *const seed_table;
    uint64_t batches = 0; /* emulation thread only */

    rdv_pixel_worker(const uint32_t *seeds, bool allow_secondary) :
        scratch(allow_secondary ? rdv_pixel_render_scratch_create() : nullptr,
                rdv_pixel_render_scratch_destroy), seed_table(seeds) {
        if (allow_secondary && std::thread::hardware_concurrency() >= 4u) {
            try {
                secondary.reset(new rdv_pixel_lane);
            } catch (...) {
                /* Keep the primary helper if the second thread is unavailable. */
            }
        }
    }
};

rdv_pixel_worker *rdv_pixel_worker_create(const uint32_t *seeds, size_t count) {
    /* Nonzero Q normalizes into the upper half of the ROM. For positive
     * Q31 seeds in this range, the optional Newton step cannot round to 0:
     * its factor is at least 2, and the rounded product stays below 2^32. */
    if (count != RDV_SEED_ROM_WORDS)
        seeds = nullptr;
    if (seeds) {
        for (size_t i = RDV_SEED_ROM_WORDS / 2; i < RDV_SEED_ROM_WORDS; ++i) {
            if (seeds[i] < 0x40000000u || seeds[i] >= 0x80000000u) {
                seeds = nullptr;
                break;
            }
        }
    }
    try {
        std::unique_ptr<rdv_pixel_worker> worker(new rdv_pixel_worker(seeds, true));
        return worker->scratch ? worker.release() : nullptr;
    } catch (...) {
        return nullptr;
    }
}

rdv_pixel_worker *rdv_pixel_worker_create_single(void) {
    try {
        return new rdv_pixel_worker(nullptr, false);
    } catch (...) {
        return nullptr;
    }
}

bool rdv_pixel_worker_single_idle(rdv_pixel_worker *worker) {
    return worker->primary.idle();
}

bool rdv_pixel_worker_seed_valid(const rdv_pixel_worker *worker, const uint32_t *seeds) {
    return seeds && worker->seed_table == seeds;
}

rdv_pixel_render_scratch *rdv_pixel_worker_render_scratch(rdv_pixel_worker *worker) {
    return worker->scratch.get();
}

void rdv_pixel_worker_destroy(rdv_pixel_worker *worker) {
    delete worker;
}

unsigned rdv_pixel_worker_helpers(const rdv_pixel_worker *worker) {
    return worker->secondary ? 2u : 1u;
}

void rdv_pixel_worker_submit(rdv_pixel_worker *worker, unsigned lane, rdv_pixel_work work,
                             void *context, unsigned begin, unsigned end) {
    (lane == 0u ? worker->primary : *worker->secondary).submit(work, context, begin, end);
}

void rdv_pixel_worker_wait(rdv_pixel_worker *worker, unsigned helpers) {
    worker->primary.wait();
    if (helpers == 2u)
        worker->secondary->wait();
    ++worker->batches;
}

uint64_t rdv_pixel_worker_batches(const rdv_pixel_worker *worker) {
    return worker->batches;
}
