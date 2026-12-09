#pragma once

// Public data model shared by the PostProver core, parsers and evaluators.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "postprover/diagnostics.h"
#include "postprover/ppb.h"
#include "postprover/report_tree.h"
#include "postprover/value.h"

namespace postprover {

using Options = std::vector<std::pair<std::string, std::string>>;

inline const std::string* Find_Option(const Options& options, const std::string& key) {
  for (const auto& option : options) {
    if (option.first == key) return &option.second;
  }
  return nullptr;
}

inline std::string Get_OptionValue(const Options& options, const std::string& key,
                               const std::string& fallback = {}) {
  const std::string* value = Find_Option(options, key);
  return value != nullptr ? *value : fallback;
}

inline bool Get_OptionBoolean(const Options& options, const std::string& key, bool fallback = false) {
  const std::string* value = Find_Option(options, key);
  if (value == nullptr) return fallback;
  return *value == "true" || *value == "1" || *value == "yes" || *value == "on";
}

struct SourceFile {
  std::string path;
  std::string text;
};

// A language neutral syntax tree.  `kind` identifies the node type, `role`
// describes how the node relates to its parent, and `text` stores the raw
// token / literal text when it is meaningful.
struct AstNode {
  std::string kind;
  std::string role;
  std::string text;
  SourceSpan span;
  std::vector<AstNode> children;
  std::vector<std::pair<std::string, std::string>> attributes;

  AstNode() = default;
  explicit AstNode(std::string kind, std::string role = {})
      : kind(std::move(kind)), role(std::move(role)) {}

  AstNode& Add_Child(AstNode child) {
    children.push_back(std::move(child));
    return *this;
  }

  AstNode& Set_Attribute(std::string key, std::string value) {
    for (auto& attribute : attributes) {
      if (attribute.first == key) {
        attribute.second = std::move(value);
        return *this;
      }
    }
    attributes.emplace_back(std::move(key), std::move(value));
    return *this;
  }

  const std::string* Get_Attribute(const std::string& key) const {
    for (const auto& attribute : attributes) {
      if (attribute.first == key) return &attribute.second;
    }
    return nullptr;
  }

  std::string Get_AttributeOrDefault(const std::string& key, const std::string& fallback = {}) const {
    const std::string* value = Get_Attribute(key);
    return value != nullptr ? *value : fallback;
  }

  const AstNode* Get_Child(const std::string& role) const {
    for (const auto& node : children) {
      if (node.role == role) return &node;
    }
    return nullptr;
  }

  AstNode* Get_Child(const std::string& role) {
    for (auto& node : children) {
      if (node.role == role) return &node;
    }
    return nullptr;
  }

  std::vector<const AstNode*> Get_ChildrenByRole(const std::string& role) const {
    std::vector<const AstNode*> out;
    for (const auto& node : children) {
      if (node.role == role) out.push_back(&node);
    }
    return out;
  }

  bool Test_Empty() const { return kind.empty(); }
};

struct ParseRequest {
  SourceFile source;
  Options options;
};

struct ParseResult {
  bool ok = true;
  AstNode ast;
  std::vector<Diagnostic> diagnostics;
  std::uint64_t tokenCount = 0;
};

class Parser {
 public:
  virtual ~Parser() = default;
  virtual std::string Get_Name() const = 0;
  virtual std::string Get_Version() const = 0;
  // Extensions used when a directory input does not specify explicit filters.
  virtual std::vector<std::string> Get_FileExtension() const { return {}; }
  virtual ParseResult ConvertFrom_Source(const ParseRequest& request) = 0;
};

// One committed source file handed to an evaluator.  The AST itself lives in
// the parse store; `root` is the only handle needed to reach it.  `path` is the
// display path relative to the task input root; `sourcePath` is the absolute
// path used to read the file when a report needs source evidence.
struct EvalDocument {
  std::string path;
  std::string sourcePath;
  ObjectId root;
  std::uint64_t tokenCount = 0;
  std::uint32_t errorCount = 0;
  std::uint32_t warningCount = 0;
  bool ok = true;
};

class StateWriter;
class StateReader;
class CheckpointControl;

struct EvalContext {
  std::string taskId;
  std::string evaluatorId;
  std::vector<EvalDocument> documents;
  PPBStore* parse = nullptr;
  PPBStore* state = nullptr;
  CheckpointControl* checkpoint = nullptr;
  // The evaluator's own report subtree.  Writes are staged in the runner's
  // transaction and become visible only after the evaluator succeeds.
  ReportTree* report = nullptr;
  ReportNodeId reportNode = kInvalidReportNode;
  Options options;
  std::string tmpDir;
  std::uint32_t attempt = 1;
};

struct EvalResult {
  bool ok = true;
  std::vector<Diagnostic> diagnostics;
};

class Evaluator {
 public:
  virtual ~Evaluator() = default;
  virtual std::string Get_Name() const = 0;
  virtual std::string Get_Version() const = 0;

  // Called once before Invoke_Evaluation; may restore previously saved state.
  virtual bool Begin_Evaluation(EvalContext& context) {
    (void)context;
    return true;
  }
  virtual EvalResult Invoke_Evaluation(EvalContext& context) = 0;

  // Optional checkpoint hooks, driven by the runner (see checkpoint.h).
  virtual bool Save_State(StateWriter& writer) {
    (void)writer;
    return true;
  }
  virtual bool Load_State(StateReader& reader) {
    (void)reader;
    return true;
  }
};

}  // namespace postprover
