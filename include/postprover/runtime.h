#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "postprover/config.h"
#include "postprover/value.h"

namespace postprover {

struct RunOptions {
  std::vector<std::string> pluginDirectories;
  std::vector<std::string> onlyTasks;
  std::string outputDirectory;
  std::string outputOverride;
  std::string formatOverride;  // json | html | markdown; empty = task format
  std::string tmpDirectory;
  std::string runId;
  std::uint64_t packSize = 256ull * 1024ull * 1024ull;
  std::size_t workers = 0;  // 0 = use all hardware threads
  bool resume = false;
  bool quiet = false;
  bool verbose = false;
  bool useStdout = false;
};

struct TaskReport {
  std::string id;
  bool ok = false;
  std::string text;  // rendered JSON / HTML / Markdown
};

struct RunSummary {
  bool ok = true;
  std::vector<TaskReport> tasks;
  std::vector<std::string> errors;
};

RunSummary Invoke_Config(const Config& config, const RunOptions& options);

// Executes an evaluator behaviour tree.  `invoke` runs one evaluator by id and
// reports whether it succeeded.  Sequence short-circuits on failure, selector
// on success, and parallel runs every child.
bool Invoke_EvaluatorTree(const EvaluatorNode& root,
                          const std::function<bool(const std::string&)>& invoke);

}  // namespace postprover
