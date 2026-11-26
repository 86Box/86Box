/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: host execution of otherwise independent triangle scanlines.
 */
#include "software_pixel_worker.h"
#include "rdv2x/seed_rom.h"

#include <condition_variable>
#include <mutex>
#include <thread>

struct rdv_pixel_worker {
    std::mutex lock;
    std::condition_variable ready;
    std::condition_variable complete;
    rdv_pixel_work work = nullptr;
    void *context = nullptr;
    unsigned begin = 0, end = 0;
    bool stopping = false;
    uint64_t batches = 0; /* emulation thread only */
    const uint32_t *const seed_table;
    std::thread thread;

    explicit rdv_pixel_worker(const uint32_t *seeds) : seed_table(seeds), thread([this] { loop(); }) {}

    ~rdv_pixel_worker() {
        {
            std::lock_guard<std::mutex> guard(lock);
            stopping = true;
        }
        ready.notify_one();
        thread.join();
    }

    void loop() {
        std::unique_lock<std::mutex> guard(lock);
        for (;;) {
            ready.wait(guard, [this] { return work || stopping; });
            if (stopping)
                return;
            guard.unlock();
            work(context, begin, end);
            guard.lock();
            work = nullptr;
            complete.notify_one();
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
        return new rdv_pixel_worker(seeds);
    } catch (...) {
        return nullptr;
    }
}

bool rdv_pixel_worker_seed_valid(const rdv_pixel_worker *worker, const uint32_t *seeds) {
    return seeds && worker->seed_table == seeds;
}

void rdv_pixel_worker_destroy(rdv_pixel_worker *worker) {
    delete worker;
}

void rdv_pixel_worker_run(rdv_pixel_worker *worker, rdv_pixel_work work, void *context,
                          unsigned split, unsigned rows) {
    {
        std::lock_guard<std::mutex> guard(worker->lock);
        worker->work = work;
        worker->context = context;
        worker->begin = split;
        worker->end = rows;
    }
    worker->ready.notify_one();
    work(context, 0, split);
    std::unique_lock<std::mutex> guard(worker->lock);
    worker->complete.wait(guard, [worker] { return !worker->work; });
    ++worker->batches;
}

uint64_t rdv_pixel_worker_batches(const rdv_pixel_worker *worker) {
    return worker->batches;
}
