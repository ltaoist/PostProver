#pragma once

#include <map>
#include <string>
#include <vector>

#include "postprover/api.h"

namespace postprover {

struct PluginConfig {
  std::string id;
  std::string kind;     // "parser" or "evaluator"
  std::string library;  // library name or path
  Options options;
};

struct InputSpec {
  std::string path;                  // file, directory or glob pattern
  bool recursive = true;             // recurse into directories
  std::vector<std::string> include;  // glob patterns; empty = parser extensions
  std::vector<std::string> exclude;  // glob patterns
};

// Evaluators are orchestrated by a small behaviour tree declared in XML.
//   <evaluator ref="id"/>                      leaf
//   <sequence> ... </sequence>                 AND, stops at first failure
//   <selector> ... </selector>                 OR, stops at first success
//   <parallel policy="all|any"> ... </parallel>
enum class EvaluatorNodeType { Evaluator, Sequence, Selector, Parallel };

struct EvaluatorNode {
  EvaluatorNodeType type = EvaluatorNodeType::Sequence;
  std::string ref;         // leaf: evaluator plugin id
  std::string name;        // optional label for diagnostics / --list
  bool requireAll = true;  // parallel: every child must succeed
  std::vector<EvaluatorNode> children;

  bool Test_Leaf() const { return type == EvaluatorNodeType::Evaluator; }
};

// Leaf ids in execution order.  The configuration loader already removes
// duplicate leaves, so this is the set of evaluators the task can invoke.
std::vector<std::string> Collect_EvaluatorIds(const EvaluatorNode& node);

struct TaskConfig {
  std::string id;
  std::string parser;
  EvaluatorNode evaluators;  // behaviour tree root (implicit sequence)
  std::vector<InputSpec> inputs;
  Options parserOptions;
  std::map<std::string, Options> evaluatorOptions;
  std::string output;
  std::string format = "json";
  bool stdoutOutput = false;
  // Report languages in display order; the first one is the default.  Empty
  // means the runtime default (en-US).
  std::vector<std::string> languages;
};

struct Config {
  std::string path;
  std::string directory;
  std::vector<PluginConfig> plugins;
  std::vector<TaskConfig> tasks;
  Options options;
};

struct ConfigLoadResult {
  bool ok = false;
  Config config;
  std::vector<std::string> errors;
};

ConfigLoadResult Import_Config(const std::string& path);

}  // namespace postprover
