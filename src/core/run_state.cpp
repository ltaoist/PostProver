#include "postprover/run_state.h"

#include <fstream>
#include <sstream>
#include <system_error>

#include "postprover/ppb.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace postprover {
namespace {

constexpr const char* kRunStateMagic = "PPRS";
constexpr std::uint32_t kFormatVersion = 1;

std::string ConvertTo_Utf8(const std::filesystem::path& path) { return path.u8string(); }

std::string Sanitize_Line(std::string value) {
  for (char& c : value) {
    if (c == '\n' || c == '\r') c = ' ';
  }
  return value;
}

std::filesystem::path Get_RunStatePath(const std::filesystem::path& workspace) {
  return workspace / "run.state";
}

}  // namespace

bool RunState::Read_RunState(const std::filesystem::path& workspace, RunStateData& out,
                             std::string& error) {
  const std::filesystem::path path = Get_RunStatePath(workspace);
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    error = "run state '" + ConvertTo_Utf8(path) + "' does not exist";
    return false;
  }
  std::string header;
  std::string runId;
  std::string taskId;
  std::string crcLine;
  if (!std::getline(stream, header) || !std::getline(stream, runId) ||
      !std::getline(stream, taskId) || !std::getline(stream, crcLine)) {
    error = "run state '" + ConvertTo_Utf8(path) + "' is truncated";
    return false;
  }

  std::istringstream headerStream(header);
  std::string magic;
  std::uint32_t version = 0;
  std::uint32_t attempt = 0;
  std::string status;
  if (!(headerStream >> magic >> version >> attempt >> status) || magic != kRunStateMagic ||
      version != kFormatVersion) {
    error = "run state '" + ConvertTo_Utf8(path) + "' has an invalid header";
    return false;
  }

  std::string payload = header + "\n" + runId + "\n" + taskId + "\n";
  std::uint32_t storedCrc = 0;
  try {
    storedCrc = static_cast<std::uint32_t>(std::stoul(crcLine));
  } catch (...) {
    error = "run state '" + ConvertTo_Utf8(path) + "' has an invalid checksum";
    return false;
  }
  if (storedCrc != Compute_Crc32c(payload.data(), payload.size())) {
    error = "run state '" + ConvertTo_Utf8(path) + "' failed its checksum";
    return false;
  }

  out.runId = runId;
  out.taskId = taskId;
  out.attempt = attempt == 0 ? 1 : attempt;
  out.status = status;
  return true;
}

bool RunState::Write_RunState(const std::filesystem::path& workspace, const RunStateData& state,
                              std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(workspace, ec);
  if (ec) {
    error = "cannot create run workspace '" + ConvertTo_Utf8(workspace) + "': " + ec.message();
    return false;
  }
  const std::filesystem::path path = Get_RunStatePath(workspace);
  const std::string runId = Sanitize_Line(state.runId);
  const std::string taskId = Sanitize_Line(state.taskId);
  const std::string status = Sanitize_Line(state.status);
  std::string payload = std::string(kRunStateMagic) + " " + std::to_string(kFormatVersion) + " " +
                        std::to_string(state.attempt) + " " + status + "\n" + runId + "\n" + taskId +
                        "\n";
  const std::uint32_t crc = Compute_Crc32c(payload.data(), payload.size());

  const std::filesystem::path temporary = workspace / "run.state.tmp";
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
      error = "cannot write run state '" + ConvertTo_Utf8(temporary) + "'";
      return false;
    }
    stream << payload << crc << "\n";
    stream.flush();
    if (!stream) {
      error = "failed while writing run state '" + ConvertTo_Utf8(temporary) + "'";
      return false;
    }
  }
  std::filesystem::remove(path, ec);
  std::filesystem::rename(temporary, path, ec);
  if (ec) {
    error = "cannot publish run state '" + ConvertTo_Utf8(path) + "': " + ec.message();
    return false;
  }
  return true;
}

std::unique_ptr<RunLock> RunLock::Acquire(const std::filesystem::path& workspace,
                                          std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(workspace, ec);
  if (ec) {
    error = "cannot create run workspace '" + ConvertTo_Utf8(workspace) + "': " + ec.message();
    return nullptr;
  }
  const std::filesystem::path path = workspace / "run.lock";
  auto lock = std::unique_ptr<RunLock>(new RunLock());
#if defined(_WIN32)
  HANDLE handle = CreateFileW(path.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    error = "run workspace '" + ConvertTo_Utf8(workspace) + "' is locked by another process";
    return nullptr;
  }
  lock->handle_ = handle;
#else
  const int descriptor = ::open(path.u8string().c_str(), O_RDWR | O_CREAT, 0666);
  if (descriptor < 0 || ::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
    if (descriptor >= 0) ::close(descriptor);
    error = "run workspace '" + ConvertTo_Utf8(workspace) + "' is locked by another process";
    return nullptr;
  }
  lock->descriptor_ = descriptor;
#endif
  return lock;
}

RunLock::~RunLock() {
#if defined(_WIN32)
  if (handle_ != nullptr) CloseHandle(static_cast<HANDLE>(handle_));
#else
  if (descriptor_ >= 0) {
    ::flock(descriptor_, LOCK_UN);
    ::close(descriptor_);
  }
#endif
}

}  // namespace postprover
