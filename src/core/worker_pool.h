#pragma once

#include <cstddef>
#include <functional>

namespace postprover {

// Minimal worker pool used by the parallel parse stage.  Work items are
// indices in [0, count); each callback also receives its worker slot so that
// callers can hand out per-worker parser instances.
class WorkerPool {
 public:
  explicit WorkerPool(std::size_t workerCount = 0);

  WorkerPool(const WorkerPool&) = delete;
  WorkerPool& operator=(const WorkerPool&) = delete;

  std::size_t Get_WorkerCount() const { return workerCount_; }

  void Invoke_Range(std::size_t count, const std::function<void(std::size_t, std::size_t)>& task);

 private:
  std::size_t workerCount_ = 1;
};

}  // namespace postprover
