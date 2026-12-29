#include "XvPixel/XvParallel.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace xv {

namespace {

struct Batch {
    const std::function<void(int, int)> *work;
    int count, grain;
    std::atomic<int> next{0};
    std::atomic<int> done{0};
    std::mutex mutex;
    std::condition_variable finished;

    bool runPart()
    {
        const int begin = next.fetch_add(grain);
        if (begin >= count)
            return false;
        const int end = std::min(begin + grain, count);
        (*work)(begin, end);
        if (done.fetch_add(end - begin) + end - begin == count) {
            const std::lock_guard lock(mutex);
            finished.notify_all();
        }
        return true;
    }
};

class Pool {
public:
    Pool()
    {
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        for (unsigned i = 1; i < std::min(cores, 24u); ++i)
            std::thread([this] { loop(); }).detach();
        m_size = int(std::min(cores, 24u));
    }

    int size() const { return m_size; }

    void run(const std::shared_ptr<Batch> &batch)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_batches.push_back(batch);
        }
        m_wake.notify_all();
        while (batch->runPart()) { }
        {
            const std::lock_guard lock(m_mutex);
            std::erase(m_batches, batch);
        }
        std::unique_lock lock(batch->mutex);
        batch->finished.wait(lock, [&] { return batch->done == batch->count; });
    }

private:
    void loop()
    {
        for (;;) {
            std::shared_ptr<Batch> batch;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [&] { return !m_batches.empty(); });
                batch = m_batches.front();
            }
            while (batch->runPart()) { }
            const std::lock_guard lock(m_mutex);
            std::erase(m_batches, batch);
        }
    }

    int m_size = 1;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<std::shared_ptr<Batch>> m_batches;
};

} // namespace

void xvParallelFor(int count, int grain, const std::function<void(int, int)> &work)
{
    if (count <= 0)
        return;
    // Never destroyed: ending threads while a DLL is unloaded blocks on Windows
    static Pool *const pool = new Pool;
    const int part = std::max({1, grain, count / (pool->size() * 3)});
    if (part >= count || pool->size() == 1) {
        work(0, count);
        return;
    }
    const auto batch = std::make_shared<Batch>();
    batch->work = &work;
    batch->count = count;
    batch->grain = part;
    pool->run(batch);
}

} // namespace xv
