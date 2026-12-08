#pragma once

// Shared Lean index used by the evaluator plugins.
//
// The analysis is purely syntactic: it tracks namespace nesting, records every
// declaration and collects the term names referenced by a declaration.  Proof
// chain evaluators then resolve those names against the project-wide index.

#include <set>
#include <string>
#include <vector>

#include "postprover/api.h"
#include "postprover/ast_view.h"

namespace postprover {

struct LeanDeclarationInfo {
  std::string name;      // short name
  std::string fullName;  // namespace-qualified name
  std::string ns;        // namespace, empty at the root
  std::string kind;      // e.g. "Lean.Decl.Theorem"
  SourceSpan span;
  ObjectId objectId;     // PPB handle of the declaration node
};

struct LeanFileAnalysis {
  std::vector<LeanDeclarationInfo> declarations;
  std::vector<std::string> imports;
  std::vector<std::string> namespaces;
  // Names introduced by top-level `variable` commands; they are file-local
  // bindings for every declaration, not project references.
  std::vector<std::string> variables;
};

// Walks one parsed file (root = Lean.File) and records declarations, imports
// and namespaces.
LeanFileAnalysis Analyze_LeanFile(const AstNodeView& root);

// Term names referenced inside a declaration subtree.  Binder names and the
// declaration's own name are skipped on purpose.
std::vector<std::string> Collect_LeanReferences(const AstNodeView& declaration);

// Term names referenced inside one child of a declaration, for example the
// "body" (proof / definition) or the "type" (statement).
std::vector<std::string> Collect_LeanReferencesIn(const AstNodeView& declaration,
                                                 const std::string& role);

// Names introduced locally by a declaration: binder groups, `let`/`have`
// names, pattern variables and names bound by binding tactics (`intro`,
// `obtain`, `rcases`, `cases`, `induction`, ...).  They are not project
// references and must not appear in the unresolved table or the dependency
// graph.
std::set<std::string> Collect_LeanBoundNames(const AstNodeView& declaration);

// Lean 核心/逻辑/内建语义名字（`rfl`、`True`、`Nat`、`Eq.symm` 等）。它们不是
// 项目引用，不应进入 unresolved 表或依赖图。
bool Test_LeanBuiltinName(const std::string& name);

// True when the subtree contains a node of the given kind (e.g. a `sorry`).
bool Test_LeanContainsKind(const AstNodeView& node, const std::string& kind);

std::string Get_LeanKindSuffix(const std::string& kind);

}  // namespace postprover
