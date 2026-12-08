#pragma once

// Run level bookkeeping: a single run id per task, the attempt counter used by
// resume, and an exclusive lock that stops two processes from writing the same
// workspace.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace postprover {

struct RunStateData {
  std::string runId;
  std::string taskId;
  std::uint32_t attempt = 1;
  std::string status = "running";  // running | complete | failed
};

class RunState {
 public:
  static bool Read_RunState(const std::filesystem::path& workspace, RunStateData& out,
                            std::string& error);
  static bool Write_RunState(const std::filesystem::path& workspace, const RunStateData& state,
                             std::string& error);
};

class RunLock {
 public:
  static std::unique_ptr<RunLock> Acquire(const std::filesystem::path& workspace,
                                          std::string& error);
  ~RunLock();

  RunLock(const RunLock&) = delete;
  RunLock& operator=(const RunLock&) = delete;
  RunLock(RunLock&&) = delete;
  RunLock& operator=(RunLock&&) = delete;

 private:
  RunLock() = default;

#if defined(_WIN32)
  void* handle_ = nullptr;
#else
  int descriptor_ = -1;
#endif
};

}  // namespace postprover
