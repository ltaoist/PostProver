#include "core/worker_pool.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace postprover {

WorkerPool::WorkerPool(std::size_t workerCount) {
  if (workerCount == 0) {
    const unsigned int hardware = std::thread::hardware_concurrency();
    workerCount = hardware == 0 ? 1 : static_cast<std::size_t>(hardware);
  }
  workerCount_ = std::max<std::size_t>(1, workerCount);
}

void WorkerPool::Invoke_Range(std::size_t count,
                              const std::function<void(std::size_t, std::size_t)>& task) {
  if (count == 0) return;
  if (workerCount_ <= 1 || count == 1) {
    for (std::size_t index = 0; index < count; ++index) task(index, 0);
    return;
  }

  const std::size_t slots = std::min(workerCount_, count);
  std::atomic<std::size_t> next{0};
  auto worker = [&](std::size_t slot) {
    for (;;) {
      const std::size_t index = next.fetch_add(1, std::memory_order_relaxed);
      if (index >= count) return;
      task(index, slot);
    }
  };

  std::vector<std::thread> threads;
  threads.reserve(slots - 1);
  for (std::size_t slot = 1; slot < slots; ++slot) threads.emplace_back(worker, slot);
  worker(0);
  for (auto& thread : threads) thread.join();
}

}  // namespace postprover
