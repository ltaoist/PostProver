#include "postprover/runtime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <unordered_set>

#include "core/report_store.h"
#include "core/report_writer.h"
#include "core/worker_pool.h"
#include "postprover/checkpoint.h"
#include "postprover/parse_store.h"
#include "postprover/plugin.h"
#include "postprover/run_state.h"
#include "postprover/translation.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace postprover {
namespace {

namespace fs = std::filesystem;

using DescriptorFunction = const PluginDescriptor* (*)();

std::string ConvertTo_Utf8(const fs::path& path) {
#if defined(_WIN32)
  std::wstring wide = path.wstring();
  std::string out;
  out.reserve(wide.size());
  for (wchar_t wc : wide) {
    std::uint32_t codepoint = static_cast<std::uint32_t>(wc);
    if (codepoint <= 0x7F) {
      out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
  }
  return out;
#else
  return path.u8string();
#endif
}

std::string Get_LastLoadError() {
#if defined(_WIN32)
  DWORD code = GetLastError();
  LPSTR buffer = nullptr;
  DWORD length = FormatMessageA(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
      code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), reinterpret_cast<LPSTR>(&buffer), 0, nullptr);
  std::string message = length != 0 && buffer != nullptr ? std::string(buffer, length) : std::string("unknown error");
  if (buffer != nullptr) LocalFree(buffer);
  while (!message.empty() && (message.back() == '\n' || message.back() == '\r' || message.back() == ' ')) {
    message.pop_back();
  }
  return message + " (error " + std::to_string(code) + ")";
#else
  const char* error = dlerror();
  return error != nullptr ? std::string(error) : std::string("unknown error");
#endif
}

void* Open_Library(const fs::path& path) {
#if defined(_WIN32)
  return reinterpret_cast<void*>(LoadLibraryW(path.wstring().c_str()));
#else
  return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void Close_Library(void* handle) {
  if (handle == nullptr) return;
#if defined(_WIN32)
  FreeLibrary(reinterpret_cast<HMODULE>(handle));
#else
  dlclose(handle);
#endif
}

void* Resolve_Symbol(void* handle, const char* name) {
#if defined(_WIN32)
  return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle), name));
#else
  return dlsym(handle, name);
#endif
}

fs::path Get_ExecutableDirectory() {
#if defined(_WIN32)
  std::vector<wchar_t> buffer(MAX_PATH);
  for (;;) {
    DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0) return fs::current_path();
    if (length < buffer.size()) {
      return fs::path(std::wstring(buffer.data(), length)).parent_path();
    }
    buffer.resize(buffer.size() * 2);
  }
#else
  std::vector<char> buffer(4096);
  ssize_t length = readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
  if (length <= 0) return fs::current_path();
  buffer[static_cast<std::size_t>(length)] = '\0';
  return fs::path(std::string(buffer.data())).parent_path();
#endif
}

std::vector<fs::path> Get_LibraryCandidate(const std::string& library, const fs::path& configDirectory,
                                        const std::vector<fs::path>& directories) {
  std::vector<fs::path> candidates;
  fs::path requested = fs::u8path(library);
  std::string fileName = requested.filename().string();
  bool hasExtension = requested.has_extension();

  std::vector<std::string> names;
  names.push_back(fileName);
#if defined(_WIN32)
  if (!hasExtension) names.push_back(fileName + ".dll");
#elif defined(__APPLE__)
  if (!hasExtension) {
    names.push_back(fileName + ".dylib");
    names.push_back("lib" + fileName + ".dylib");
  }
#else
  if (!hasExtension) {
    names.push_back(fileName + ".so");
    names.push_back("lib" + fileName + ".so");
  }
#endif

  auto append = [&](const fs::path& directory) {
    for (const auto& name : names) {
      fs::path candidate = directory / requested.parent_path() / name;
      candidate = candidate.lexically_normal();
      if (std::find(candidates.begin(), candidates.end(), candidate) == candidates.end()) {
        candidates.push_back(candidate);
      }
    }
  };

  if (requested.is_absolute()) {
    for (const auto& name : names) {
      fs::path candidate = requested.parent_path() / name;
      candidate = candidate.lexically_normal();
      if (std::find(candidates.begin(), candidates.end(), candidate) == candidates.end()) {
        candidates.push_back(candidate);
      }
    }
    return candidates;
  }

  append(configDirectory);
  for (const auto& directory : directories) append(directory);
  append(fs::current_path());
  return candidates;
}

struct LoadedPlugin {
  PluginConfig config;
  void* library = nullptr;
  const PluginDescriptor* descriptor = nullptr;
  void* instance = nullptr;
  Parser* parser = nullptr;
  Evaluator* evaluator = nullptr;

  ~LoadedPlugin() {
    if (instance != nullptr && descriptor != nullptr && descriptor->destroy != nullptr) {
      descriptor->destroy(instance);
    }
    parser = nullptr;
    evaluator = nullptr;
    instance = nullptr;
    Close_Library(library);
    library = nullptr;
  }
};

struct PluginLoadResult {
  std::unique_ptr<LoadedPlugin> plugin;
  std::string error;
};

PluginLoadResult Import_Plugin(const PluginConfig& config, const fs::path& configDirectory,
                            const std::vector<fs::path>& directories) {
  PluginLoadResult result;
  std::vector<fs::path> candidates = Get_LibraryCandidate(config.library, configDirectory, directories);
  fs::path chosen;
  for (const auto& candidate : candidates) {
    std::error_code ec;
    if (fs::exists(candidate, ec)) {
      chosen = candidate;
      break;
    }
  }
  if (chosen.empty()) {
    std::ostringstream message;
    message << "cannot find library '" << config.library << "' for plugin '" << config.id << "' (searched:";
    for (const auto& candidate : candidates) message << ' ' << ConvertTo_Utf8(candidate);
    message << ')';
    result.error = message.str();
    return result;
  }

  void* handle = Open_Library(chosen);
  if (handle == nullptr) {
    result.error = "failed to load " + ConvertTo_Utf8(chosen) + ": " + Get_LastLoadError();
    return result;
  }

  auto descriptorFunction = reinterpret_cast<DescriptorFunction>(Resolve_Symbol(handle, POSTPROVER_PLUGIN_ENTRY));
  if (descriptorFunction == nullptr) {
    result.error = ConvertTo_Utf8(chosen) + " does not export " + POSTPROVER_PLUGIN_ENTRY;
    Close_Library(handle);
    return result;
  }
  const PluginDescriptor* descriptor = descriptorFunction();
  if (descriptor == nullptr) {
    result.error = ConvertTo_Utf8(chosen) + " returned a null plugin descriptor";
    Close_Library(handle);
    return result;
  }
  if (descriptor->abiVersion != POSTPROVER_PLUGIN_ABI_VERSION) {
    result.error = ConvertTo_Utf8(chosen) + " uses plugin ABI version " + std::to_string(descriptor->abiVersion) +
                   ", expected " + std::to_string(POSTPROVER_PLUGIN_ABI_VERSION);
    Close_Library(handle);
    return result;
  }
  if (descriptor->kind == nullptr || config.kind != descriptor->kind) {
    result.error = ConvertTo_Utf8(chosen) + " reports kind '" + (descriptor->kind != nullptr ? descriptor->kind : "") +
                   "', configuration expects '" + config.kind + "'";
    Close_Library(handle);
    return result;
  }
  if (descriptor->create == nullptr || descriptor->destroy == nullptr) {
    result.error = ConvertTo_Utf8(chosen) + " has an incomplete plugin descriptor";
    Close_Library(handle);
    return result;
  }

  void* instance = descriptor->create(config.options);
  if (instance == nullptr) {
    result.error = "plugin '" + config.id + "' failed to create its " + config.kind + " instance";
    Close_Library(handle);
    return result;
  }

  auto loaded = std::make_unique<LoadedPlugin>();
  loaded->config = config;
  loaded->library = handle;
  loaded->descriptor = descriptor;
  loaded->instance = instance;
  if (config.kind == "parser") {
    loaded->parser = static_cast<Parser*>(instance);
  } else {
    loaded->evaluator = static_cast<Evaluator*>(instance);
  }
  result.plugin = std::move(loaded);
  return result;
}

Options Merge_Option(const Options& defaults, const Options& overrides) {
  Options merged = defaults;
  for (const auto& item : overrides) {
    bool replaced = false;
    for (auto& existing : merged) {
      if (existing.first == item.first) {
        existing.second = item.second;
        replaced = true;
        break;
      }
    }
    if (!replaced) merged.push_back(item);
  }
  return merged;
}

bool Test_Error(const std::vector<Diagnostic>& diagnostics) {
  for (const auto& diagnostic : diagnostics) {
    if (diagnostic.severity == Severity::Error) return true;
  }
  return false;
}

fs::path Resolve_Path(const fs::path& base, const std::string& requested) {
  fs::path path = fs::u8path(requested);
  if (path.is_absolute()) return path.lexically_normal();
  return (base / path).lexically_normal();
}

bool Test_PathUnder(const fs::path& root, const fs::path& file) {
  const fs::path relative = file.lexically_relative(root);
  if (relative.empty()) return false;
  return relative.begin() == relative.end() || *relative.begin() != "..";
}

// Reports never expose absolute paths: every document is shown relative to the
// common ancestor of the task inputs (the project directory of a Lean corpus).
fs::path Compute_InputRoot(const std::vector<fs::path>& files) {
  if (files.empty()) return {};
  fs::path root = files.front().parent_path();
  for (const auto& file : files) {
    while (!root.empty() && !Test_PathUnder(root, file)) root = root.parent_path();
    if (root.empty()) break;
  }
  return root;
}

std::string Make_DisplayPath(const fs::path& root, const fs::path& file) {
  if (!root.empty()) {
    const fs::path relative = file.lexically_relative(root);
    if (!relative.empty() && (relative.begin() == relative.end() || *relative.begin() != "..")) {
      return relative.generic_u8string();
    }
  }
  return file.filename().u8string();
}

std::string ConvertTo_NormalizedPath(std::string value) {
  std::replace(value.begin(), value.end(), '\\', '/');
  return value;
}

bool Test_GlobPattern(const std::string& value) {
  return value.find_first_of("*?[") != std::string::npos;
}

std::string ConvertTo_GlobRegex(const std::string& pattern) {
  std::string result = "^";
  for (std::size_t i = 0; i < pattern.size(); ++i) {
    const char c = pattern[i];
    if (c == '*') {
      if (i + 1 < pattern.size() && pattern[i + 1] == '*') {
        if (i + 2 < pattern.size() && pattern[i + 2] == '/') {
          result += "(?:.*/)?";
          i += 2;
        } else {
          result += ".*";
          ++i;
        }
      } else {
        result += "[^/]*";
      }
    } else if (c == '?') {
      result += "[^/]";
    } else {
      static const std::string special = ".^$|()[]{}+\\";
      if (special.find(c) != std::string::npos) result.push_back('\\');
      result.push_back(c);
    }
  }
  result += "$";
  return result;
}

bool Test_Glob(const std::string& pattern, const std::string& value) {
  try {
    auto flags = std::regex::ECMAScript;
#if defined(_WIN32)
    flags |= std::regex::icase;
#endif
    const std::regex expression(ConvertTo_GlobRegex(ConvertTo_NormalizedPath(pattern)), flags);
    return std::regex_match(ConvertTo_NormalizedPath(value), expression);
  } catch (...) {
    return false;
  }
}

bool Test_Pattern(const std::string& pattern, const std::string& relativePath,
                    const std::string& fileName) {
  const std::string normalized = ConvertTo_NormalizedPath(pattern);
  if (normalized.find('/') == std::string::npos) return Test_Glob(normalized, fileName);
  if (Test_Glob(normalized, relativePath)) return true;
  if (normalized.rfind("**/", 0) != 0 && Test_Glob("**/" + normalized, relativePath)) return true;
  return false;
}

bool Test_AnyPattern(const std::vector<std::string>& patterns, const std::string& relativePath,
                const std::string& fileName) {
  for (const auto& pattern : patterns) {
    if (Test_Pattern(pattern, relativePath, fileName)) return true;
  }
  return false;
}

bool Test_Excluded(const std::vector<std::string>& patterns, const std::string& relativePath,
                const std::string& fileName) {
  for (const auto& pattern : patterns) {
    if (Test_Pattern(pattern, relativePath, fileName)) return true;
    if (pattern.find('/') != std::string::npos) continue;
    // A bare name such as "build" excludes any path component.
    std::string normalized = ConvertTo_NormalizedPath(relativePath);
    std::size_t start = 0;
    while (start <= normalized.size()) {
      const std::size_t slash = normalized.find('/', start);
      const std::string component =
          normalized.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
      if (!component.empty() && Test_Glob(pattern, component)) return true;
      if (slash == std::string::npos) break;
      start = slash + 1;
    }
  }
  return false;
}

std::vector<std::string> Get_DefaultIncludePattern(const std::vector<std::string>& extensions) {
  std::vector<std::string> patterns;
  for (const auto& extension : extensions) {
    if (extension.empty()) continue;
    if (Test_GlobPattern(extension)) {
      patterns.push_back(extension);
    } else if (extension.front() == '.') {
      patterns.push_back("*" + extension);
    } else {
      patterns.push_back("*." + extension);
    }
  }
  return patterns;
}

std::vector<fs::path> Expand_InputSpec(const std::vector<InputSpec>& inputs,
                                       const fs::path& configDirectory,
                                       const std::vector<std::string>& parserExtensions,
                                       std::vector<std::string>& errors) {
  std::vector<fs::path> files;
  std::unordered_set<std::string> seen;
  const std::vector<std::string> defaultPatterns = Get_DefaultIncludePattern(parserExtensions);

  auto Add_File = [&](const fs::path& path) {
    const fs::path normalized = path.lexically_normal();
    const std::string key = normalized.generic_u8string();
    if (seen.insert(key).second) files.push_back(normalized);
  };

  for (const auto& input : inputs) {
    const fs::path requested = fs::u8path(input.path);
    const fs::path full = requested.is_absolute() ? requested : (configDirectory / requested);
    const std::vector<std::string>& include =
        input.include.empty() ? defaultPatterns : input.include;
    const std::size_t before = files.size();

    if (Test_GlobPattern(input.path)) {
      const std::string fullText = full.lexically_normal().generic_u8string();
      const std::size_t globPosition = fullText.find_first_of("*?[");
      const std::size_t slash =
          globPosition == std::string::npos ? std::string::npos : fullText.rfind('/', globPosition);
      std::string baseText = slash == std::string::npos ? std::string(".") : fullText.substr(0, slash);
      if (baseText.empty()) baseText = "/";
      const std::string pattern =
          slash == std::string::npos ? fullText : fullText.substr(slash + 1);
      const fs::path base = fs::u8path(baseText);
      std::error_code ec;
      if (!fs::is_directory(base, ec)) {
        errors.push_back("input '" + input.path + "' has no existing base directory");
        continue;
      }
      fs::recursive_directory_iterator iterator(
          base, fs::directory_options::skip_permission_denied, ec);
      const fs::recursive_directory_iterator end;
      for (; !ec && iterator != end; iterator.increment(ec)) {
        const fs::directory_entry& entry = *iterator;
        std::error_code entryError;
        if (entry.is_directory(entryError)) {
          const std::string relative = entry.path().lexically_relative(base).generic_u8string();
          if (Test_Excluded(input.exclude, relative, entry.path().filename().u8string())) {
            iterator.disable_recursion_pending();
          }
          continue;
        }
        if (!entry.is_regular_file(entryError)) continue;
        const std::string relative = entry.path().lexically_relative(base).generic_u8string();
        const std::string fileName = entry.path().filename().u8string();
        if (!Test_Glob(pattern, relative)) continue;
        if (!include.empty() && !Test_AnyPattern(include, relative, fileName)) continue;
        if (Test_Excluded(input.exclude, relative, fileName)) continue;
        Add_File(entry.path());
      }
      if (ec) {
        errors.push_back("failed while expanding input '" + input.path + "': " + ec.message());
      }
      if (files.size() == before) {
        errors.push_back("input '" + input.path + "' matched no files");
      }
      continue;
    }

    std::error_code ec;
    const fs::file_status status = fs::status(full, ec);
    if (ec || !fs::exists(status)) {
      errors.push_back("input path does not exist: " + input.path);
      continue;
    }

    if (fs::is_regular_file(status)) {
      Add_File(full);
      continue;
    }
    if (!fs::is_directory(status)) {
      errors.push_back("input path is neither a file nor a directory: " + input.path);
      continue;
    }

    if (input.recursive) {
      fs::recursive_directory_iterator iterator(
          full, fs::directory_options::skip_permission_denied, ec);
      const fs::recursive_directory_iterator end;
      for (; !ec && iterator != end; iterator.increment(ec)) {
        const fs::directory_entry& entry = *iterator;
        std::error_code entryError;
        if (entry.is_directory(entryError)) {
          const std::string relative = entry.path().lexically_relative(full).generic_u8string();
          if (Test_Excluded(input.exclude, relative, entry.path().filename().u8string())) {
            iterator.disable_recursion_pending();
          }
          continue;
        }
        if (!entry.is_regular_file(entryError)) continue;
        const std::string relative = entry.path().lexically_relative(full).generic_u8string();
        const std::string fileName = entry.path().filename().u8string();
        if (!include.empty() && !Test_AnyPattern(include, relative, fileName)) continue;
        if (Test_Excluded(input.exclude, relative, fileName)) continue;
        Add_File(entry.path());
      }
    } else {
      fs::directory_iterator iterator(full, fs::directory_options::skip_permission_denied, ec);
      const fs::directory_iterator end;
      for (; !ec && iterator != end; iterator.increment(ec)) {
        const fs::directory_entry& entry = *iterator;
        std::error_code entryError;
        if (!entry.is_regular_file(entryError)) continue;
        const std::string relative = entry.path().lexically_relative(full).generic_u8string();
        const std::string fileName = entry.path().filename().u8string();
        if (!include.empty() && !Test_AnyPattern(include, relative, fileName)) continue;
        if (Test_Excluded(input.exclude, relative, fileName)) continue;
        Add_File(entry.path());
      }
    }
    if (ec) {
      errors.push_back("failed while scanning input directory '" + input.path + "': " + ec.message());
    }
    if (files.size() == before) {
      errors.push_back("input directory '" + input.path + "' matched no files");
    }
  }

  std::sort(files.begin(), files.end(), [](const fs::path& left, const fs::path& right) {
    return left.generic_u8string() < right.generic_u8string();
  });
  return files;
}

fs::path Add_LanguageSuffix(const fs::path& path, const std::string& language) {
  if (path.has_extension()) {
    return path.parent_path() /
           fs::path(path.stem().u8string() + "." + language + path.extension().u8string());
  }
  return fs::path(path.u8string() + "." + language);
}

bool Read_File(const fs::path& path, std::string& content, std::string& error) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    error = "unable to read file: " + ConvertTo_Utf8(path);
    return false;
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  content = buffer.str();
  return true;
}

bool Write_File(const fs::path& path, const std::string& content, std::string& error) {
  std::error_code ec;
  if (path.has_parent_path()) {
    fs::create_directories(path.parent_path(), ec);
  }
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream) {
    error = "unable to write file: " + ConvertTo_Utf8(path);
    return false;
  }
  stream.write(content.data(), static_cast<std::streamsize>(content.size()));
  if (!stream) {
    error = "failed while writing file: " + ConvertTo_Utf8(path);
    return false;
  }
  return true;
}

struct SelectedTask {
  const TaskConfig* config = nullptr;
  const LoadedPlugin* parser = nullptr;
  std::vector<const LoadedPlugin*> evaluators;
};

struct TaskWorkspace {
  std::string runId;
  fs::path path;
};

fs::path Get_WorkspaceRoot(const RunOptions& options) {
  return Resolve_Path(fs::current_path(), options.tmpDirectory);
}

bool Find_ResumeWorkspace(const fs::path& root, const std::string& taskId, TaskWorkspace& out) {
  std::error_code ec;
  if (!fs::is_directory(root, ec)) return false;
  bool hasIncomplete = false;
  bool hasAny = false;
  fs::file_time_type incompleteTime{};
  fs::file_time_type anyTime{};
  TaskWorkspace incomplete;
  TaskWorkspace any;
  for (fs::directory_iterator iterator(root, ec), end; !ec && iterator != end; iterator.increment(ec)) {
    std::error_code entryError;
    if (!iterator->is_directory(entryError)) continue;
    RunStateData state;
    std::string error;
    if (!RunState::Read_RunState(iterator->path(), state, error)) continue;
    if (state.taskId != taskId) continue;
    std::error_code timeError;
    auto stamp = fs::last_write_time(iterator->path() / "run.state", timeError);
    if (timeError) stamp = fs::last_write_time(iterator->path(), timeError);
    TaskWorkspace candidate;
    candidate.path = iterator->path();
    candidate.runId = state.runId.empty() ? iterator->path().filename().u8string() : state.runId;
    if (state.status != "complete") {
      if (!hasIncomplete || stamp > incompleteTime) {
        incomplete = candidate;
        incompleteTime = stamp;
        hasIncomplete = true;
      }
    } else if (!hasAny || stamp > anyTime) {
      any = candidate;
      anyTime = stamp;
      hasAny = true;
    }
  }
  if (hasIncomplete) {
    out = incomplete;
    return true;
  }
  if (hasAny) {
    out = any;
    return true;
  }
  return false;
}

TaskWorkspace Get_TaskWorkspace(const RunOptions& options, const std::string& taskId) {
  // The caller guarantees a non-empty tmp directory.  Relative paths are
  // resolved against the current working directory, so tmp-dir="tmp" creates
  // ./tmp next to the process working directory.
  const fs::path root = Get_WorkspaceRoot(options);
  TaskWorkspace workspace;
  if (options.runId.empty()) {
    const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    workspace.runId = taskId + "-" + std::to_string(stamp);
  } else {
    workspace.runId = options.runId + "-" + taskId;
  }
  workspace.path = root / workspace.runId;
  return workspace;
}

void Snapshot_Config(const Config& config, const fs::path& workspace) {
  if (config.path.empty()) return;
  const fs::path target = workspace / "config.snapshot";
  std::error_code ec;
  if (fs::exists(target, ec)) return;
  std::string content;
  std::string error;
  if (!Read_File(fs::u8path(config.path), content, error)) return;
  Write_File(target, content, error);
}

}  // namespace

bool Invoke_EvaluatorTree(const EvaluatorNode& root,
                          const std::function<bool(const std::string&)>& invoke) {
  switch (root.type) {
    case EvaluatorNodeType::Evaluator:
      return invoke(root.ref);
    case EvaluatorNodeType::Sequence:
      for (const auto& child : root.children) {
        if (!Invoke_EvaluatorTree(child, invoke)) return false;
      }
      return true;
    case EvaluatorNodeType::Selector:
      for (const auto& child : root.children) {
        if (Invoke_EvaluatorTree(child, invoke)) return true;
      }
      return false;
    case EvaluatorNodeType::Parallel: {
      bool anyOk = false;
      bool allOk = true;
      for (const auto& child : root.children) {
        const bool ok = Invoke_EvaluatorTree(child, invoke);
        anyOk = anyOk || ok;
        allOk = allOk && ok;
      }
      return root.requireAll ? allOk : anyOk;
    }
  }
  return false;
}

struct ReportFileRecord {
  std::string path;
  bool ok = true;
  std::uint64_t tokens = 0;
  std::uint64_t errors = 0;
  std::uint64_t warnings = 0;
  std::string error;
};

std::string Escape_MarkdownCell(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    if (c == '|') {
      out += "\\|";
    } else if (c == '\n' || c == '\r') {
      out.push_back(' ');
    } else {
      out.push_back(c);
    }
  }
  return out;
}

std::string Build_FileTable(const std::vector<ReportFileRecord>& files) {
  std::string out = "| " + Message("report.files.table.file") + " | " +
                    Message("report.files.table.status") + " | " +
                    Message("report.files.table.tokens") + " | " +
                    Message("report.files.table.errors") + " | " +
                    Message("report.files.table.warnings") + " | " +
                    Message("report.files.table.message") + " |\n" +
                    "| --- | --- | --- | --- | --- | --- |\n";
  for (const auto& file : files) {
    out += "| " + Escape_MarkdownCell(file.path) + " | " +
           Message(file.ok ? "report.files.status.ok" : "report.files.status.failed") + " | " +
           std::to_string(file.tokens) + " | " + std::to_string(file.errors) + " | " +
           std::to_string(file.warnings) + " | " + Escape_MarkdownCell(file.error) + " |\n";
  }
  return out;
}

std::string Get_SeverityKey(Severity severity) {
  switch (severity) {
    case Severity::Note: return "diagnostic.severity.note";
    case Severity::Warning: return "diagnostic.severity.warning";
    case Severity::Error: return "diagnostic.severity.error";
  }
  return "diagnostic.severity.error";
}

std::string Build_DiagnosticsTable(const std::vector<Diagnostic>& findings) {
  std::string out = Message("report.diagnostics.description") + "\n\n";
  if (findings.empty()) {
    out += Message("report.diagnostics.empty") + "\n";
    return out;
  }
  out += "| " + Message("report.diagnostics.table.severity") + " | " +
         Message("report.diagnostics.table.code") + " | " +
         Message("report.diagnostics.table.location") + " | " +
         Message("report.diagnostics.table.message") + " |\n" +
         "| --- | --- | --- | --- |\n";
  for (const auto& finding : findings) {
    std::string location = finding.file;
    if (!location.empty()) {
      location += ":" + std::to_string(finding.span.begin.line) + ":" +
                  std::to_string(finding.span.begin.column);
    }
    out += "| " + Message(Get_SeverityKey(finding.severity)) + " | " +
           Escape_MarkdownCell(finding.code) + " | " + Escape_MarkdownCell(location) + " | " +
           Escape_MarkdownCell(finding.message) + " |\n";
  }
  return out;
}

std::string Build_RootSummary(const std::string& taskId, const std::string& parserId,
                              const std::string& parserName, const std::string& parserVersion,
                              const std::vector<ReportFileRecord>& files,
                              const std::vector<Diagnostic>& findings, bool taskOk,
                              const std::vector<std::string>& taskErrors) {
  std::uint64_t okFiles = 0;
  std::uint64_t errors = 0;
  std::uint64_t warnings = 0;
  for (const auto& file : files) {
    if (file.ok) ++okFiles;
  }
  for (const auto& finding : findings) {
    if (finding.severity == Severity::Error) ++errors;
    else if (finding.severity == Severity::Warning) ++warnings;
  }
  std::string out;
  out += Message("report.summary.experimental") + "\n\n";
  out += "- " + Message("report.summary.task", {taskId}) + "\n";
  out += "- " + Message("report.summary.parser", {parserName, parserId, parserVersion}) + "\n";
  out += "- " +
         Message(taskOk ? "report.summary.result.ok" : "report.summary.result.failed") + "\n";
  out += "- " +
         Message("report.summary.files",
                 {std::to_string(okFiles), std::to_string(files.size())}) +
         "\n";
  out += "- " + Message("report.summary.errors", {std::to_string(errors)}) + "\n";
  out += "- " + Message("report.summary.warnings", {std::to_string(warnings)}) + "\n";
  if (!taskErrors.empty()) {
    out += "\n" + Message("report.summary.task_errors") + "\n";
    for (const auto& error : taskErrors) out += "- " + error + "\n";
  }
  out += "## " + Message("report.summary.heading") + "\n\n";
  out += Message("report.summary.tree") + "\n\n";
  out += "- " + Message("report.summary.json") + "\n";
  out += "- " + Message("report.summary.html") + "\n";
  out += "- " + Message("report.summary.markdown") + "\n\n";
  out += Message("report.summary.commit") + "\n";
  return out;
}

RunSummary Invoke_Config(const Config& config, const RunOptions& options) {
  RunSummary summary;
  if (options.tmpDirectory.empty()) {
    summary.ok = false;
    summary.errors.push_back(
        "no temporary directory configured; pass --tmp-dir <dir> or set "
        "<runtime tmp-dir=\"...\"/> in the configuration");
    return summary;
  }
  const fs::path configDirectory = fs::u8path(config.directory);

  std::vector<fs::path> pluginDirectories;
  for (const auto& directory : options.pluginDirectories) {
    pluginDirectories.push_back(Resolve_Path(configDirectory, directory));
  }
  pluginDirectories.push_back(Get_ExecutableDirectory());
  pluginDirectories.push_back(Get_ExecutableDirectory() / "plugins");

  std::map<std::string, std::unique_ptr<LoadedPlugin>> plugins;
  std::map<std::string, std::string> pluginErrors;

  for (const auto& pluginConfig : config.plugins) {
    PluginLoadResult loaded = Import_Plugin(pluginConfig, configDirectory, pluginDirectories);
    if (!loaded.plugin) {
      pluginErrors[pluginConfig.id] = loaded.error;
      summary.errors.push_back(loaded.error);
      summary.ok = false;
      if (!options.quiet) std::cerr << "plugin error: " << loaded.error << '\n';
      continue;
    }
    if (options.verbose) {
      std::cerr << "loaded " << pluginConfig.kind << " plugin '" << pluginConfig.id << "' from "
                << ConvertTo_Utf8(fs::path(loaded.plugin->config.library)) << '\n';
    }
    plugins[pluginConfig.id] = std::move(loaded.plugin);
  }

  std::vector<const TaskConfig*> selected;
  if (options.onlyTasks.empty()) {
    for (const auto& task : config.tasks) selected.push_back(&task);
  } else {
    for (const auto& requested : options.onlyTasks) {
      const TaskConfig* found = nullptr;
      for (const auto& task : config.tasks) {
        if (task.id == requested) {
          found = &task;
          break;
        }
      }
      if (found == nullptr) {
        summary.errors.push_back("unknown task '" + requested + "'");
        summary.ok = false;
      } else {
        selected.push_back(found);
      }
    }
  }

  if (!options.outputOverride.empty() && selected.size() > 1) {
    summary.errors.push_back("--output can only be used together with a single --task");
    summary.ok = false;
  }

  for (const TaskConfig* taskConfig : selected) {
    TaskReport taskReport;
    taskReport.id = taskConfig->id;
    const auto taskStarted = std::chrono::steady_clock::now();
    if (!options.quiet) {
      std::cerr << taskConfig->id << ": started\n";
    }

    std::vector<std::string> taskErrors;
    std::vector<ReportFileRecord> fileRecords;
    std::vector<Diagnostic> findings;
    ReportFormat reportFormat = ReportFormat::Json;
    {
      const std::string requested =
          options.formatOverride.empty() ? taskConfig->format : options.formatOverride;
      if (!ConvertFrom_ReportFormat(requested, reportFormat)) {
        taskErrors.push_back("unsupported report format '" + requested +
                             "' (use json, html or markdown)");
      }
    }
    const LoadedPlugin* parserPlugin = nullptr;
    auto parserIt = plugins.find(taskConfig->parser);
    if (parserIt != plugins.end()) {
      parserPlugin = parserIt->second.get();
    } else {
      auto errorIt = pluginErrors.find(taskConfig->parser);
      taskErrors.push_back(errorIt != pluginErrors.end()
                               ? errorIt->second
                               : "parser plugin '" + taskConfig->parser + "' is not available");
    }

    std::vector<std::string> evaluatorIds = Collect_EvaluatorIds(taskConfig->evaluators);
    std::map<std::string, const LoadedPlugin*> evaluatorPlugins;
    bool evaluatorPluginsOk = true;
    for (const auto& evaluatorId : evaluatorIds) {
      auto it = plugins.find(evaluatorId);
      if (it != plugins.end()) {
        evaluatorPlugins[evaluatorId] = it->second.get();
      } else {
        auto errorIt = pluginErrors.find(evaluatorId);
        taskErrors.push_back(errorIt != pluginErrors.end()
                                 ? errorIt->second
                                 : "evaluator plugin '" + evaluatorId + "' is not available");
        evaluatorPluginsOk = false;
      }
    }

    bool taskOk = taskErrors.empty();

    std::vector<std::string> languages = taskConfig->languages;
    if (languages.empty()) languages.push_back("en-US");
    fs::path localeDirectory = Get_ExecutableDirectory() / "res" / "locale";
    if (const std::string* custom = Find_Option(config.options, "locale-dir")) {
      localeDirectory = Resolve_Path(configDirectory, *custom);
    }
    std::string translationError;
    std::shared_ptr<TranslationSet> translations =
        TranslationSet::Load(localeDirectory, languages, translationError);
    if (!translations) {
      taskErrors.push_back(translationError);
      taskOk = false;
    }

    std::vector<EvalDocument> evalDocuments;
    std::unique_ptr<ParseStore> parseStore;
    std::unique_ptr<ReportStore> reportStore;
    TaskWorkspace workspace;
    RunStateData runState;
    std::unique_ptr<RunLock> runLock;

    if (parserPlugin != nullptr) {
      const std::string parserId = parserPlugin->config.id;

      std::string environmentError;
      if (options.resume && options.runId.empty()) {
        TaskWorkspace discovered;
        if (Find_ResumeWorkspace(Get_WorkspaceRoot(options), taskConfig->id, discovered)) {
          workspace = discovered;
        } else {
          workspace = Get_TaskWorkspace(options, taskConfig->id);
        }
      } else {
        workspace = Get_TaskWorkspace(options, taskConfig->id);
      }
      if (!options.runId.empty() && !options.resume) {
        std::error_code existsError;
        if (fs::exists(workspace.path / "run.state", existsError)) {
          environmentError = "run id '" + workspace.runId +
                             "' already exists; use --resume to continue or pick another id";
        }
      }
      if (environmentError.empty()) {
        runLock = RunLock::Acquire(workspace.path, environmentError);
      }
      if (!runLock) {
        taskErrors.push_back(environmentError);
        taskOk = false;
      } else {
        runState.runId = workspace.runId;
        runState.taskId = taskConfig->id;
        runState.attempt = 1;
        if (options.resume) {
          RunStateData previous;
          std::string readError;
          if (RunState::Read_RunState(workspace.path, previous, readError)) {
            if (previous.taskId != taskConfig->id) {
              taskErrors.push_back("run id '" + workspace.runId + "' belongs to task '" +
                                   previous.taskId + "'");
              taskOk = false;
              runLock.reset();
            } else {
              runState.attempt = previous.attempt + 1;
            }
          }
        }
      }
      if (runLock) {
        std::string stateError;
        if (!RunState::Write_RunState(workspace.path, runState, stateError)) {
          taskErrors.push_back(stateError);
          taskOk = false;
        }
        Snapshot_Config(config, workspace.path);

        ReportStore::Options reportOptions;
        reportOptions.directory = workspace.path / "report";
        reportOptions.packSize = options.packSize;
        std::string reportError;
        const bool resumeReport =
            options.resume && fs::exists(ReportStore::Get_LogPath(reportOptions.directory));
        reportStore = resumeReport ? ReportStore::Open_Store(reportOptions, reportError)
                                   : ReportStore::Create_Store(reportOptions, reportError);
        if (!reportStore) {
          taskErrors.push_back(reportError);
          taskOk = false;
        }
      }

      ParseStore::Options storeOptions;
      storeOptions.directory = workspace.path / "parse";
      storeOptions.packSize = options.packSize;
      const bool resumeParse =
          runLock != nullptr && options.resume &&
          fs::exists(ParseStore::Get_ManifestPath(storeOptions.directory));
      std::string storeError;
      if (runLock == nullptr) {
        // The workspace is unusable; the task has already failed.
      } else if (resumeParse) {
        parseStore = ParseStore::Open_Store(storeOptions, storeError);
        if (!parseStore) {
          taskErrors.push_back(storeError);
          taskOk = false;
        } else {
          const std::vector<ParseRecord>& records = parseStore->Get_Log().Get_RecordList();
          std::vector<fs::path> recordPaths;
          recordPaths.reserve(records.size());
          for (const auto& record : records) recordPaths.push_back(fs::u8path(record.path));
          const fs::path inputRoot = Compute_InputRoot(recordPaths);
          for (const auto& record : records) {
            const bool recordOk = record.status == ParseStatus::Ok && record.root.Test_Valid();
            const std::string displayPath =
                Make_DisplayPath(inputRoot, fs::u8path(record.path));
            ReportFileRecord fileRecord;
            fileRecord.path = displayPath;
            fileRecord.ok = recordOk;
            fileRecord.tokens = record.tokenCount;
            fileRecord.errors = record.errorCount;
            fileRecord.warnings = record.warningCount;
            fileRecords.push_back(std::move(fileRecord));
            EvalDocument document;
            document.path = displayPath;
            document.sourcePath = record.path;
            document.root = record.root;
            document.tokenCount = record.tokenCount;
            document.errorCount = record.errorCount;
            document.warningCount = record.warningCount;
            document.ok = recordOk;
            evalDocuments.push_back(std::move(document));
          }
          if (options.verbose) {
            std::cerr << taskConfig->id << ": resumed " << evalDocuments.size()
                      << " parsed file(s) from " << ConvertTo_Utf8(storeOptions.directory) << '\n';
          } else if (!options.quiet) {
            std::cerr << taskConfig->id << ": resumed " << evalDocuments.size()
                      << " parsed file(s)\n";
          }
        }
      } else {
        if (options.resume) {
          std::error_code cleanupError;
          fs::remove_all(storeOptions.directory, cleanupError);
        }
        parseStore = ParseStore::Create_Store(storeOptions, storeError);
        if (!parseStore) {
          taskErrors.push_back(storeError);
          taskOk = false;
        } else if (options.verbose) {
          std::cerr << taskConfig->id << ": parse store -> " << ConvertTo_Utf8(storeOptions.directory) << '\n';
        }
      }

      if (parseStore && !resumeParse) {
        Options parserOptions = Merge_Option(parserPlugin->config.options, taskConfig->parserOptions);
        std::vector<std::string> expansionErrors;
        const std::vector<fs::path> inputFiles =
            Expand_InputSpec(taskConfig->inputs, configDirectory,
                             parserPlugin->parser->Get_FileExtension(), expansionErrors);
        for (const auto& expansionError : expansionErrors) {
          taskErrors.push_back(expansionError);
          taskOk = false;
        }
        if (inputFiles.empty() && expansionErrors.empty()) {
          taskErrors.push_back("has no input files");
          taskOk = false;
        }
        if (!options.quiet) {
          std::cerr << taskConfig->id << ": " << inputFiles.size() << " input file(s)\n";
        }

        struct ParseJobResult {
          std::string displayPath;
          std::string sourcePath;
          SourceFile source;
          ParseResult parsed;
          std::string readError;
          bool readOk = false;
        };
        std::vector<ParseJobResult> jobResults(inputFiles.size());
        const fs::path inputRoot = Compute_InputRoot(inputFiles);
        for (std::size_t index = 0; index < inputFiles.size(); ++index) {
          jobResults[index].displayPath = Make_DisplayPath(inputRoot, inputFiles[index]);
          jobResults[index].sourcePath = ConvertTo_Utf8(inputFiles[index]);
        }

        std::size_t workerCount =
            options.workers == 0 ? static_cast<std::size_t>(std::thread::hardware_concurrency())
                                 : options.workers;
        workerCount = std::max<std::size_t>(1, workerCount);
        workerCount = std::min<std::size_t>(
            workerCount, std::max<std::size_t>(1, inputFiles.size()));

        std::vector<Parser*> parsers(workerCount, parserPlugin->parser);
        std::vector<void*> extraParserInstances;
        bool extraParserOk = true;
        for (std::size_t slot = 1; slot < workerCount; ++slot) {
          void* instance = parserPlugin->descriptor->create(parserOptions);
          if (instance == nullptr) {
            extraParserOk = false;
            break;
          }
          extraParserInstances.push_back(instance);
          parsers[slot] = static_cast<Parser*>(instance);
        }
        if (!extraParserOk) {
          for (void* instance : extraParserInstances) parserPlugin->descriptor->destroy(instance);
          extraParserInstances.clear();
          parsers.assign(1, parserPlugin->parser);
          workerCount = 1;
          if (options.verbose) {
            std::cerr << taskConfig->id << ": parser plugin cannot be instantiated per worker, "
                         "falling back to a single worker\n";
          }
        }

        if (!inputFiles.empty()) {
          std::atomic<std::size_t> completedFiles{0};
          std::mutex progressMutex;
          const std::size_t totalFiles = inputFiles.size();
          const std::size_t progressStep = std::max<std::size_t>(1, totalFiles / 10);
          auto noteProgress = [&]() {
            const std::size_t done = completedFiles.fetch_add(1) + 1;
            if (options.quiet) return;
            if (done != totalFiles && (done % progressStep) != 0) return;
            std::lock_guard<std::mutex> lock(progressMutex);
            std::cerr << taskConfig->id << ": parsed " << done << "/" << totalFiles
                      << " file(s)\n";
          };
          WorkerPool pool(workerCount);
          pool.Invoke_Range(inputFiles.size(), [&](std::size_t index, std::size_t slot) {
            ParseJobResult& result = jobResults[index];
            SourceFile source;
            source.path = result.displayPath;
            std::string readError;
            if (!Read_File(inputFiles[index], source.text, readError)) {
              result.readError = "unable to read file: " + result.displayPath;
              noteProgress();
              return;
            }
            ParseRequest request;
            request.source = std::move(source);
            request.options = parserOptions;
            result.parsed = parsers[slot]->ConvertFrom_Source(request);
            result.source = std::move(request.source);
            result.readOk = true;
            noteProgress();
          });
        }
        for (void* instance : extraParserInstances) parserPlugin->descriptor->destroy(instance);
        extraParserInstances.clear();

        for (auto& result : jobResults) {
          if (!result.readOk) {
            ReportFileRecord fileRecord;
            fileRecord.path = result.displayPath;
            fileRecord.ok = false;
            fileRecord.error = result.readError;
            fileRecords.push_back(std::move(fileRecord));
            taskErrors.push_back(result.readError);
            taskOk = false;
            if (parseStore) {
              AstNode emptyTree;
              std::string commitError;
              parseStore->Commit_File(result.sourcePath, 0, emptyTree, 0, ParseStatus::Failed,
                                      commitError);
            }
            continue;
          }

          for (auto& diagnostic : result.parsed.diagnostics) {
            if (diagnostic.file.empty()) diagnostic.file = result.displayPath;
          }
          const bool parseOk = result.parsed.ok && !Test_Error(result.parsed.diagnostics);
          std::uint32_t errorCount = 0;
          std::uint32_t warningCount = 0;
          for (const auto& diagnostic : result.parsed.diagnostics) {
            if (diagnostic.severity == Severity::Error) ++errorCount;
            else if (diagnostic.severity == Severity::Warning) ++warningCount;
          }
          ReportFileRecord fileRecord;
          fileRecord.path = result.displayPath;
          fileRecord.ok = parseOk;
          fileRecord.tokens = result.parsed.tokenCount;
          fileRecord.errors = errorCount;
          fileRecord.warnings = warningCount;
          fileRecords.push_back(std::move(fileRecord));
          for (const auto& diagnostic : result.parsed.diagnostics) findings.push_back(diagnostic);
          if (!parseOk) {
            taskOk = false;
            taskErrors.push_back("parse errors in " + result.displayPath);
          }

          ObjectId rootId;
          if (parseStore) {
            const std::uint64_t fingerprint = Compute_Fingerprint(result.source.text);
            std::string commitError;
            rootId = parseStore->Commit_File(
                result.sourcePath, fingerprint, result.parsed.ast, result.parsed.tokenCount,
                parseOk ? ParseStatus::Ok : ParseStatus::Failed, commitError, errorCount,
                warningCount);
            if (!rootId.Test_Valid() && parseOk) {
              taskErrors.push_back(commitError);
              taskOk = false;
            }
          }

          EvalDocument evalDocument;
          evalDocument.path = result.displayPath;
          evalDocument.sourcePath = result.sourcePath;
          evalDocument.root = rootId;
          evalDocument.tokenCount = result.parsed.tokenCount;
          evalDocument.errorCount = errorCount;
          evalDocument.warningCount = warningCount;
          evalDocument.ok = parseOk;
          evalDocuments.push_back(std::move(evalDocument));

          // The AST now lives in the parse store; release the in-memory copy.
          result.parsed = ParseResult();
          result.source.text.clear();
        }

        if (!options.quiet) {
          std::cerr << taskConfig->id << ": parse complete (" << inputFiles.size()
                    << " file(s))\n";
        }

        if (parseStore) {
          std::string freezeError;
          if (!parseStore->Seal_And_Freeze(freezeError)) {
            taskErrors.push_back(freezeError);
            taskOk = false;
          }
        }
      }

      if (reportStore) {
        ReportTree& tree = reportStore->Get_Tree();
        std::string reportError;
        if (!tree.Begin_Transaction("files", reportError)) {
          taskErrors.push_back(reportError);
          taskOk = false;
        } else {
          const ReportNodeId root = tree.Get_Root();
          tree.Set_Title(root, taskConfig->id, reportError);
          tree.Set_Content(root,
                           Build_RootSummary(taskConfig->id, parserPlugin->config.id,
                                             parserPlugin->parser->Get_Name(),
                                             parserPlugin->parser->Get_Version(), fileRecords,
                                             findings, taskOk, taskErrors),
                           reportError);
          ReportNodeId filesNode = kInvalidReportNode;
          if (!tree.Find_Child(root, "files", filesNode)) {
            tree.Create_Node(root, "files", Message("report.files.title"), filesNode, reportError);
          }
          tree.Set_Content(filesNode,
                           Message("report.files.description") + "\n\n" +
                               Build_FileTable(fileRecords),
                           reportError);
          if (!tree.Commit(reportError) ||
              !reportStore->Commit_Tree(tree, "files", runState.attempt, reportError)) {
            taskErrors.push_back(reportError);
            taskOk = false;
          }
        }
      }
    }

    if (!evalDocuments.empty() && evaluatorPluginsOk) {
      auto invokeEvaluator = [&](const LoadedPlugin* evaluatorPlugin) -> bool {
        const std::string evaluatorId = evaluatorPlugin->config.id;
        const auto evaluatorStarted = std::chrono::steady_clock::now();
        auto reportElapsed = [&]() {
          const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - evaluatorStarted)
                                   .count();
          return std::to_string(elapsed);
        };
        if (reportStore && options.resume && reportStore->Test_Committed(evaluatorId)) {
          if (!options.quiet) {
            std::cerr << taskConfig->id << ": evaluator '" << evaluatorId
                      << "' already committed, skipped\n";
          }
          return true;
        }
        if (!options.quiet) {
          std::cerr << taskConfig->id << ": evaluator '" << evaluatorId << "' running\n";
        }

        ReportTree* reportTree = reportStore ? &reportStore->Get_Tree() : nullptr;
        ReportNodeId reportNode = kInvalidReportNode;
        std::string transactionError;
        if (reportTree != nullptr) {
          if (!reportTree->Begin_Transaction(evaluatorId, transactionError)) {
            taskErrors.push_back("evaluator '" + evaluatorId + "': " + transactionError);
            return false;
          }
          std::string evaluatorTitle = evaluatorPlugin->evaluator->Get_Name();
          if (translations) {
            const std::string titleKey = "evaluator." + evaluatorId + ".title";
            if (translations->Get_Translator(translations->Get_DefaultLanguage())
                    .Test_HasKey(titleKey)) {
              evaluatorTitle = Message(titleKey);
            }
          }
          if (!reportTree->Create_Node(reportTree->Get_Root(), evaluatorId, evaluatorTitle,
                                       reportNode, transactionError)) {
            reportTree->Rollback();
            taskErrors.push_back("evaluator '" + evaluatorId + "': " + transactionError);
            if (!options.quiet) {
              std::cerr << taskConfig->id << ": evaluator '" << evaluatorId << "' failed ("
                        << reportElapsed() << " ms)\n";
            }
            return false;
          }
        }

        const fs::path evaluatorDirectory = workspace.path / "eval" / evaluatorId;
        PPBStoreOptions stateOptions;
        stateOptions.directory = evaluatorDirectory / "state";
        stateOptions.packSize = options.packSize;
        std::string stateError;
        std::unique_ptr<PPBStore> stateStore;
        std::unique_ptr<CheckpointControl> checkpoint;
        if (options.resume) PPBStore::Recover_Packs(stateOptions.directory, stateError);
        stateStore = PPBStore::Create_Store(stateOptions, stateError);
        bool stateOk = stateStore != nullptr;
        if (stateOk) {
          checkpoint = CheckpointControl::Open(evaluatorDirectory, stateError);
          stateOk = checkpoint != nullptr;
        }

        EvalContext context;
        context.taskId = taskConfig->id;
        context.evaluatorId = evaluatorId;
        context.documents = evalDocuments;
        context.parse = parseStore ? &parseStore->Get_ObjectStore() : nullptr;
        context.state = stateStore.get();
        context.checkpoint = checkpoint.get();
        context.report = reportTree;
        context.reportNode = reportNode;
        context.tmpDir = workspace.path.empty() ? std::string{} : ConvertTo_Utf8(workspace.path);
        context.attempt = runState.attempt;
        auto optionIt = taskConfig->evaluatorOptions.find(evaluatorId);
        context.options = Merge_Option(
            evaluatorPlugin->config.options,
            optionIt != taskConfig->evaluatorOptions.end() ? optionIt->second : Options{});

        EvalResult evaluated;
        if (!stateOk) {
          taskErrors.push_back("evaluator '" + evaluatorId + "': " + stateError);
          taskOk = false;
          Diagnostic diagnostic;
          diagnostic.severity = Severity::Error;
          diagnostic.code = "evaluator.state-unavailable";
          diagnostic.message = stateError;
          evaluated.ok = false;
          evaluated.diagnostics.push_back(std::move(diagnostic));
        }

        bool evaluatorOk = stateOk && evaluatorPlugin->evaluator->Begin_Evaluation(context);
        if (stateOk && !evaluatorOk) {
          Diagnostic diagnostic;
          diagnostic.severity = Severity::Error;
          diagnostic.code = "evaluator.begin-failed";
          diagnostic.message = "evaluator '" + evaluatorId + "' failed to initialize";
          evaluated.ok = false;
          evaluated.diagnostics.push_back(std::move(diagnostic));
        }
        if (evaluatorOk && checkpoint && checkpoint->Test_Resumed()) {
          StateReader reader(*stateStore);
          if (!evaluatorPlugin->evaluator->Load_State(reader)) {
            evaluatorOk = false;
            Diagnostic diagnostic;
            diagnostic.severity = Severity::Error;
            diagnostic.code = "evaluator.load-state-failed";
            diagnostic.message = "evaluator '" + evaluatorId + "' failed to load its state";
            evaluated.ok = false;
            evaluated.diagnostics.push_back(std::move(diagnostic));
          }
        }
        if (evaluatorOk) {
          evaluated = evaluatorPlugin->evaluator->Invoke_Evaluation(context);
          evaluatorOk = evaluated.ok && !Test_Error(evaluated.diagnostics);
        }
        if (evaluatorOk && stateStore) {
          StateWriter writer(*stateStore);
          if (!evaluatorPlugin->evaluator->Save_State(writer)) {
            evaluatorOk = false;
            Diagnostic diagnostic;
            diagnostic.severity = Severity::Error;
            diagnostic.code = "evaluator.save-state-failed";
            diagnostic.message = "evaluator '" + evaluatorId + "' failed to save its state";
            evaluated.ok = false;
            evaluated.diagnostics.push_back(std::move(diagnostic));
          }
        }
        if (stateStore) {
          std::string sealError;
          if (!stateStore->Seal_Store(sealError) && evaluatorOk) {
            evaluatorOk = false;
            Diagnostic diagnostic;
            diagnostic.severity = Severity::Error;
            diagnostic.code = "evaluator.state-seal-failed";
            diagnostic.message = sealError;
            evaluated.ok = false;
            evaluated.diagnostics.push_back(std::move(diagnostic));
          }
        }

        for (auto& diagnostic : evaluated.diagnostics) {
          if (diagnostic.file.empty()) diagnostic.file = evaluatorId;
        }
        for (const auto& diagnostic : evaluated.diagnostics) findings.push_back(diagnostic);

        if (evaluatorOk && reportTree != nullptr) {
          std::string commitError;
          if (!reportTree->Commit(commitError) ||
              (reportStore && !reportStore->Commit_Tree(*reportTree, evaluatorId,
                                                        runState.attempt, commitError))) {
            evaluatorOk = false;
            Diagnostic diagnostic;
            diagnostic.severity = Severity::Error;
            diagnostic.code = "report.commit-failed";
            diagnostic.message = commitError;
            diagnostic.file = evaluatorId;
            evaluated.ok = false;
            evaluated.diagnostics.push_back(diagnostic);
            findings.push_back(diagnostic);
          }
        } else if (reportTree != nullptr) {
          reportTree->Rollback();
        }

        if (!evaluatorOk) {
          taskOk = false;
          taskErrors.push_back("evaluator '" + evaluatorId + "' reported a failure");
        }
        if (!options.quiet) {
          std::cerr << taskConfig->id << ": evaluator '" << evaluatorId << "' "
                    << (evaluatorOk ? "done" : "failed") << " (" << reportElapsed()
                    << " ms)\n";
        }
        return evaluatorOk;
      };

      const bool evaluatorTreeOk = Invoke_EvaluatorTree(
          taskConfig->evaluators, [&](const std::string& evaluatorId) -> bool {
            auto found = evaluatorPlugins.find(evaluatorId);
            if (found == evaluatorPlugins.end()) return false;
            return invokeEvaluator(found->second);
          });
      if (!evaluatorTreeOk) taskOk = false;
    } else if (!evalDocuments.empty()) {
      // Evaluator plugins are unavailable; the task errors already explain why.
    }

    if (reportStore) {
      ReportTree& tree = reportStore->Get_Tree();
      std::string reportError;
      const std::string parserId = parserPlugin != nullptr ? parserPlugin->config.id : taskConfig->parser;
      const std::string parserName =
          parserPlugin != nullptr ? parserPlugin->parser->Get_Name() : std::string();
      const std::string parserVersion =
          parserPlugin != nullptr ? parserPlugin->parser->Get_Version() : std::string();
      if (!tree.Begin_Transaction("diagnostics", reportError)) {
        taskErrors.push_back(reportError);
        taskOk = false;
      } else {
        const ReportNodeId root = tree.Get_Root();
        tree.Set_Content(root,
                         Build_RootSummary(taskConfig->id, parserId, parserName, parserVersion,
                                           fileRecords, findings, taskOk, taskErrors),
                         reportError);
        ReportNodeId diagnosticsNode = kInvalidReportNode;
        if (!tree.Find_Child(root, "diagnostics", diagnosticsNode)) {
          tree.Create_Node(root, "diagnostics", Message("report.diagnostics.title"), diagnosticsNode,
                           reportError);
        }
        tree.Set_Content(diagnosticsNode, Build_DiagnosticsTable(findings), reportError);
        if (!tree.Commit(reportError) ||
            !reportStore->Commit_Tree(tree, "diagnostics", runState.attempt, reportError)) {
          taskErrors.push_back(reportError);
          taskOk = false;
        }
      }
      std::string sealError;
      if (!reportStore->Seal(sealError)) {
        taskErrors.push_back(sealError);
        taskOk = false;
      }
    }

    ReportRenderOptions renderOptions;
    renderOptions.translations = translations.get();
    if (translations) renderOptions.language = translations->Get_DefaultLanguage();

    taskReport.ok = taskOk;
    taskReport.text = reportStore ? Render_Report(reportStore->Get_Tree(), reportFormat,
                                                  renderOptions)
                                  : std::string();

    if (!taskOk) summary.ok = false;
    for (const auto& error : taskErrors) {
      if (error.find("parse errors in") != std::string::npos) continue;
      summary.errors.push_back("task '" + taskConfig->id + "': " + error);
    }

    if (runLock) {
      runState.status = taskOk ? "complete" : "failed";
      std::string stateError;
      if (!RunState::Write_RunState(workspace.path, runState, stateError)) {
        summary.errors.push_back("task '" + taskConfig->id + "': " + stateError);
        summary.ok = false;
      }
    }

    // Persist the centralized report.
    fs::path outputPath;
    bool toStdout = options.useStdout || (taskConfig->stdoutOutput && options.outputDirectory.empty() &&
                                          options.outputOverride.empty());
    if (!options.useStdout) {
      if (!options.outputOverride.empty() && selected.size() == 1) {
        outputPath = Resolve_Path(fs::current_path(), options.outputOverride);
      } else if (!options.outputDirectory.empty()) {
        outputPath = Resolve_Path(fs::current_path(), options.outputDirectory) /
                     (taskConfig->id + Get_ReportExtension(reportFormat));
      } else if (!taskConfig->output.empty()) {
        outputPath = Resolve_Path(configDirectory, taskConfig->output);
        if (!options.formatOverride.empty() && outputPath.has_extension()) {
          outputPath.replace_extension(Get_ReportExtension(reportFormat));
        }
      } else {
        toStdout = true;
      }
    }

    if (toStdout) {
      std::cout << taskReport.text;
      if (taskReport.text.empty() || taskReport.text.back() != '\n') std::cout << '\n';
      std::cout.flush();
    } else if (reportFormat == ReportFormat::Html && reportStore) {
      fs::path directory = outputPath;
      if (directory.has_extension()) directory.replace_extension();
      std::string writeError;
      if (!Write_HtmlReport(reportStore->Get_Tree(), directory, writeError,
                            Get_ExecutableDirectory() / "res", renderOptions)) {
        summary.errors.push_back("task '" + taskConfig->id + "': " + writeError);
        summary.ok = false;
      } else if (!options.quiet) {
        std::cerr << taskConfig->id << ": report -> " << ConvertTo_Utf8(directory / "index.html")
                  << '\n';
      }
    } else {
      const std::vector<std::string> outputLanguages =
          translations ? translations->Get_Languages() : std::vector<std::string>{};
      if (outputLanguages.size() > 1) {
        for (const auto& language : outputLanguages) {
          ReportRenderOptions languageOptions = renderOptions;
          languageOptions.language = language;
          const std::string text =
              reportStore ? Render_Report(reportStore->Get_Tree(), reportFormat, languageOptions)
                          : std::string();
          const fs::path languagePath = Add_LanguageSuffix(outputPath, language);
          std::string writeError;
          if (!Write_ReportFile(languagePath, text, writeError)) {
            summary.errors.push_back("task '" + taskConfig->id + "': " + writeError);
            summary.ok = false;
            break;
          }
          if (!options.quiet) {
            std::cerr << taskConfig->id << ": report -> " << ConvertTo_Utf8(languagePath) << '\n';
          }
        }
      } else {
        std::string writeError;
        if (!Write_ReportFile(outputPath, taskReport.text, writeError)) {
          summary.errors.push_back("task '" + taskConfig->id + "': " + writeError);
          summary.ok = false;
        } else if (!options.quiet) {
          std::cerr << taskConfig->id << ": report -> " << ConvertTo_Utf8(outputPath) << '\n';
        }
      }
    }
    if (!options.quiet && !toStdout) {
      const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - taskStarted)
                               .count();
      std::cerr << taskConfig->id << ": " << (taskOk ? "succeeded" : "failed") << " in "
                << elapsed << " ms\n";
    }

    summary.tasks.push_back(std::move(taskReport));
  }

  return summary;
}

}  // namespace postprover
