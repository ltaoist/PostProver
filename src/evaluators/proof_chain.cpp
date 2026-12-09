#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "evaluators/lean_analysis.h"
#include "postprover/ast_view.h"
#include "postprover/plugin.h"
#include "postprover/translation.h"

namespace {

namespace pp = postprover;

// Degree rankings show this many declarations per direction.
constexpr int kGraphTop = 10;

std::string Encode_Base64(const std::string& data) {
  static const char table[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((data.size() + 2) / 3 * 4);
  std::size_t index = 0;
  while (index + 2 < data.size()) {
    const std::uint32_t chunk = (static_cast<unsigned char>(data[index]) << 16) |
                                (static_cast<unsigned char>(data[index + 1]) << 8) |
                                static_cast<unsigned char>(data[index + 2]);
    out.push_back(table[(chunk >> 18) & 0x3F]);
    out.push_back(table[(chunk >> 12) & 0x3F]);
    out.push_back(table[(chunk >> 6) & 0x3F]);
    out.push_back(table[chunk & 0x3F]);
    index += 3;
  }
  const std::size_t rest = data.size() - index;
  if (rest == 1) {
    const std::uint32_t chunk = static_cast<unsigned char>(data[index]) << 16;
    out.push_back(table[(chunk >> 18) & 0x3F]);
    out.push_back(table[(chunk >> 12) & 0x3F]);
    out += "==";
  } else if (rest == 2) {
    const std::uint32_t chunk = (static_cast<unsigned char>(data[index]) << 16) |
                                (static_cast<unsigned char>(data[index + 1]) << 8);
    out.push_back(table[(chunk >> 18) & 0x3F]);
    out.push_back(table[(chunk >> 12) & 0x3F]);
    out.push_back(table[(chunk >> 6) & 0x3F]);
    out.push_back('=');
  }
  return out;
}

std::string Read_SourceFile(const std::string& path) {
  std::ifstream stream(std::filesystem::u8path(path), std::ios::binary);
  if (!stream.is_open()) return {};
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  return buffer.str();
}

// Slices the declaration's source text out of its file.  Very long bodies are
// truncated so that a single lazy-loaded code file stays small.
std::string Slice_Code(const std::string& source, const pp::SourceSpan& span) {
  if (source.empty()) return {};
  std::size_t begin = span.begin.offset;
  std::size_t end = span.end.offset;
  if (begin >= source.size() || end <= begin) return {};
  if (end > source.size()) end = source.size();
  constexpr std::size_t kLimit = 24000;
  bool truncated = false;
  if (end - begin > kLimit) {
    end = begin + kLimit;
    while (end > begin && (static_cast<unsigned char>(source[end]) & 0xC0) == 0x80) --end;
    truncated = true;
  }
  std::string text = source.substr(begin, end - begin);
  if (truncated) text += "\n-- ... (truncated)\n";
  return text;
}

std::string Escape_Cell(const std::string& text) {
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

std::vector<std::string> Split_Dots(const std::string& text) {
  std::vector<std::string> parts;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    const std::size_t end = text.find('.', begin);
    const std::string part =
        end == std::string::npos ? text.substr(begin) : text.substr(begin, end - begin);
    if (!part.empty()) parts.push_back(part);
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return parts;
}

std::vector<std::string> Split_Options(const std::string& text) {
  std::vector<std::string> items;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    const std::size_t end = text.find(',', begin);
    std::string item = end == std::string::npos ? text.substr(begin) : text.substr(begin, end - begin);
    const std::size_t first = item.find_first_not_of(" \t");
    const std::size_t last = item.find_last_not_of(" \t");
    item = first == std::string::npos ? std::string() : item.substr(first, last - first + 1);
    if (!item.empty()) items.push_back(std::move(item));
    if (end == std::string::npos) break;
    begin = end + 1;
  }
  return items;
}

int Get_IntOption(const pp::Options& options, const std::string& name, int fallback) {
  try {
    return std::stoi(pp::Get_OptionValue(options, name, std::to_string(fallback)));
  } catch (...) {
    return fallback;
  }
}

pp::AstNodeView Find_Role(const pp::AstNodeView& node, const std::string& role) {
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    const pp::AstNodeView child = node.Get_Child(index);
    if (child.Get_Role() == role) return child;
  }
  return pp::AstNodeView();
}

struct DeclarationNode {
  pp::LeanDeclarationInfo info;
  std::string file;        // display path, relative to the task input root
  std::string sourcePath;  // absolute path used to slice source evidence
  std::vector<std::string> bodyReferences;  // references in the proof / definition body
  std::set<std::string> localNames;         // binders, patterns, tactic-introduced names
  std::vector<int> dependencies;            // resolved body references
  std::uint64_t indegree = 0;
  bool sorryProof = false;
};

struct TraceStats {
  std::uint64_t reachable = 0;
  int maxDepth = 0;
  bool cycle = false;
};

// Prefer a real proof over a `sorry` stub, then the declaration with more
// body references.  Duplicate names across files are common in this corpus.
bool Better_Declaration(int left, int right, const std::vector<DeclarationNode>& nodes) {
  if (nodes[left].sorryProof != nodes[right].sorryProof) return !nodes[left].sorryProof;
  if (nodes[left].bodyReferences.size() != nodes[right].bodyReferences.size()) {
    return nodes[left].bodyReferences.size() > nodes[right].bodyReferences.size();
  }
  return left < right;
}

bool Better_Node(const DeclarationNode& left, const DeclarationNode& right) {
  if (left.sorryProof != right.sorryProof) return !left.sorryProof;
  return left.bodyReferences.size() > right.bodyReferences.size();
}

int Pick_Best(const std::vector<int>& candidates, const std::vector<DeclarationNode>& nodes) {
  int best = -1;
  for (int index : candidates) {
    if (best < 0 || Better_Declaration(index, best, nodes)) best = index;
  }
  return best;
}

int Resolve_Name(const std::string& raw, int self, const std::vector<std::string>& namespaceParts,
                 const std::map<std::string, int>& fullNames,
                 const std::map<std::string, std::vector<int>>& shortCandidates,
                 const std::vector<DeclarationNode>& nodes) {
  if (raw.size() < 2 || raw.front() == '.') return -1;
  auto direct = fullNames.find(raw);
  if (direct != fullNames.end()) {
    return direct->second == self ? -1 : direct->second;
  }
  for (std::size_t count = namespaceParts.size(); count > 0; --count) {
    std::string candidate;
    for (std::size_t index = 0; index < count; ++index) {
      if (!candidate.empty()) candidate.push_back('.');
      candidate += namespaceParts[index];
    }
    candidate += ".";
    candidate += raw;
    auto found = fullNames.find(candidate);
    if (found != fullNames.end()) {
      return found->second == self ? -1 : found->second;
    }
  }
  auto shortFound = shortCandidates.find(raw);
  if (shortFound != shortCandidates.end()) {
    const int best = Pick_Best(shortFound->second, nodes);
    if (best >= 0 && best != self) return best;
  }
  return -1;
}

TraceStats Trace_From(int root, const std::vector<DeclarationNode>& nodes) {
  TraceStats stats;
  struct Frame {
    int node = 0;
    std::size_t next = 0;
    int depth = 0;
  };
  std::vector<char> color(nodes.size(), 0);
  std::vector<Frame> stack;
  stack.push_back(Frame{root, 0, 0});
  color[root] = 1;
  stats.reachable = 1;
  while (!stack.empty()) {
    Frame& frame = stack.back();
    const auto& dependencies = nodes[frame.node].dependencies;
    if (frame.next >= dependencies.size()) {
      color[frame.node] = 2;
      stack.pop_back();
      continue;
    }
    const int dependency = dependencies[frame.next++];
    if (color[dependency] == 1) {
      stats.cycle = true;
      continue;
    }
    if (color[dependency] != 0) continue;
    color[dependency] = 1;
    ++stats.reachable;
    stats.maxDepth = std::max(stats.maxDepth, frame.depth + 1);
    stack.push_back(Frame{dependency, 0, frame.depth + 1});
  }
  return stats;
}

std::string Escape_Json_Label(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(c);
    } else if (c == '\n' || c == '\r') {
      out.push_back(' ');
    } else {
      out.push_back(c);
    }
  }
  return out;
}

// Iterative Kosaraju SCC; returns the component id of every node and fills
// `sizes` with the size of each component.
std::vector<int> Compute_Scc(const std::vector<DeclarationNode>& nodes,
                             std::vector<int>& sizes) {
  const int count = static_cast<int>(nodes.size());
  std::vector<std::vector<int>> reverse(static_cast<std::size_t>(count));
  for (int index = 0; index < count; ++index) {
    for (int dependency : nodes[index].dependencies) reverse[dependency].push_back(index);
  }

  std::vector<char> visited(static_cast<std::size_t>(count), 0);
  std::vector<int> order;
  order.reserve(static_cast<std::size_t>(count));
  struct Frame {
    int node = 0;
    std::size_t next = 0;
  };
  for (int start = 0; start < count; ++start) {
    if (visited[start]) continue;
    visited[start] = 1;
    std::vector<Frame> stack;
    stack.push_back(Frame{start, 0});
    while (!stack.empty()) {
      Frame& frame = stack.back();
      const auto& dependencies = nodes[frame.node].dependencies;
      if (frame.next < dependencies.size()) {
        const int dependency = dependencies[frame.next++];
        if (!visited[dependency]) {
          visited[dependency] = 1;
          stack.push_back(Frame{dependency, 0});
        }
        continue;
      }
      order.push_back(frame.node);
      stack.pop_back();
    }
  }

  std::vector<int> component(static_cast<std::size_t>(count), -1);
  int current = 0;
  for (int position = count - 1; position >= 0; --position) {
    const int start = order[static_cast<std::size_t>(position)];
    if (component[start] != -1) continue;
    component[start] = current;
    int size = 1;
    std::vector<int> stack{start};
    while (!stack.empty()) {
      const int node = stack.back();
      stack.pop_back();
      for (int previous : reverse[node]) {
        if (component[previous] != -1) continue;
        component[previous] = current;
        ++size;
        stack.push_back(previous);
      }
    }
    sizes.push_back(size);
    ++current;
  }
  return component;
}

class ProofChainEvaluator final : public pp::Evaluator {
 public:
  std::string Get_Name() const override { return "Lean Proof Chains"; }
  std::string Get_Version() const override { return "1.0.0"; }

  pp::EvalResult Invoke_Evaluation(pp::EvalContext& context) override {
    pp::EvalResult result;
    if (context.report == nullptr || context.reportNode == pp::kInvalidReportNode) {
      result.ok = false;
      pp::Diagnostic diagnostic;
      diagnostic.severity = pp::Severity::Error;
      diagnostic.code = "report.node-missing";
      diagnostic.message = "the task runner did not provide a report node";
      result.diagnostics.push_back(std::move(diagnostic));
      return result;
    }

    const int limit = std::max(1, Get_IntOption(context.options, "limit", 40));
    const int unresolvedLimit = std::max(0, Get_IntOption(context.options, "unresolvedLimit", 100));

    // 1. Collect declarations and their proof-body references.
    std::vector<DeclarationNode> nodes;
    for (const auto& document : context.documents) {
      if (!document.ok || context.parse == nullptr) continue;
      const pp::LeanFileAnalysis analysis =
          pp::Analyze_LeanFile(pp::AstNodeView(context.parse, document.root));
      for (const auto& declaration : analysis.declarations) {
        DeclarationNode node;
        node.info = declaration;
        node.file = document.path;
        node.sourcePath = document.sourcePath.empty() ? document.path : document.sourcePath;
        const pp::AstNodeView declarationView(context.parse, declaration.objectId);
        node.bodyReferences = pp::Collect_LeanReferencesIn(declarationView, "body");
        node.localNames = pp::Collect_LeanBoundNames(declarationView);
        // `variable` commands bind names for the whole file; they are locals,
        // not project references (e.g. `D.m` where `D` is a section variable).
        for (const auto& variable : analysis.variables) node.localNames.insert(variable);
        const pp::AstNodeView body = Find_Role(declarationView, "body");
        node.sorryProof = pp::Test_LeanContainsKind(body, "Lean.Term.Sorry");
        nodes.push_back(std::move(node));
      }
    }

    // 2. Merge declarations that share a full name.  Namespaces may be re-opened
    //    in several files (and the corpus holds both `Challenge` and `Solution`
    //    copies), so the same name can be collected twice; keep one node and
    //    prefer the real proof.
    std::vector<DeclarationNode> merged;
    std::map<std::string, int> mergedIndex;
    for (auto& node : nodes) {
      auto found = mergedIndex.find(node.info.fullName);
      if (found == mergedIndex.end()) {
        mergedIndex[node.info.fullName] = static_cast<int>(merged.size());
        merged.push_back(std::move(node));
        continue;
      }
      if (Better_Node(node, merged[found->second])) merged[found->second] = std::move(node);
    }
    nodes = std::move(merged);

    // Declaration source is sliced on demand and handed to the HTML exporter
    // through a hidden `_sources` node; it becomes one small lazy-loaded file
    // per declaration instead of bloating every graph page.
    std::map<std::string, std::string> sourceCache;
    std::vector<std::string> codeTexts(nodes.size());
    std::vector<char> codeLoaded(nodes.size(), 0);
    auto code_of = [&](int index) -> const std::string& {
      static const std::string empty;
      if (!codeLoaded[static_cast<std::size_t>(index)]) {
        codeLoaded[static_cast<std::size_t>(index)] = 1;
        auto found = sourceCache.find(nodes[index].sourcePath);
        if (found == sourceCache.end()) {
          found = sourceCache.emplace(nodes[index].sourcePath,
                                      Read_SourceFile(nodes[index].sourcePath)).first;
        }
        codeTexts[static_cast<std::size_t>(index)] =
            Slice_Code(found->second, nodes[index].info.span);
      }
      return codeTexts[static_cast<std::size_t>(index)];
    };

    // 3. Build name indexes.  Duplicate full names are resolved to the best
    //    declaration (real proof beats `sorry`, more references win).
    std::map<std::string, std::vector<int>> fullCandidates;
    std::map<std::string, std::vector<int>> shortCandidates;
    for (int index = 0; index < static_cast<int>(nodes.size()); ++index) {
      fullCandidates[nodes[index].info.fullName].push_back(index);
      shortCandidates[nodes[index].info.name].push_back(index);
    }
    std::map<std::string, int> fullNames;
    for (const auto& entry : fullCandidates) {
      fullNames[entry.first] = Pick_Best(entry.second, nodes);
    }

    // 4. Resolve proof dependencies and count indegrees.
    struct UnresolvedInfo {
      std::uint64_t count = 0;
      std::string sampleFrom;
      std::string sampleFile;
    };
    std::map<std::string, UnresolvedInfo> unresolved;
    std::uint64_t unresolvedTotal = 0;
    std::set<std::pair<int, std::string>> seenUnresolved;
    std::uint64_t edgeCount = 0;
    for (int index = 0; index < static_cast<int>(nodes.size()); ++index) {
      const std::vector<std::string> namespaceParts = Split_Dots(nodes[index].info.ns);
      std::set<int> dependencies;
      for (const auto& reference : nodes[index].bodyReferences) {
        // Names bound locally (binder, pattern, intro/obtain/...) and Lean's
        // own builtin constants (`rfl`, `Nat`, `Eq.symm`, ...) are not project
        // references at all.
        if (nodes[index].localNames.count(reference) != 0) continue;
        // Projection / field access on a local value (e.g. `D.m`,
        // `H.2`) is still local: the base name is bound in this proof.
        const std::size_t dot = reference.find('.');
        if (dot != std::string::npos &&
            nodes[index].localNames.count(reference.substr(0, dot)) != 0) {
          // `D.m` is a field projection on a local value, but Lean also uses
          // dot notation for lemmas in the type's namespace
          // (`D.integral_forms_long`).  Keep the latter if its suffix names a
          // project declaration.
          const std::string suffix = reference.substr(dot + 1);
          const int target = Resolve_Name(suffix, index, namespaceParts, fullNames,
                                          shortCandidates, nodes);
          if (target >= 0 && target != index) dependencies.insert(target);
          continue;
        }
        if (pp::Test_LeanBuiltinName(reference)) continue;
        const int target =
            Resolve_Name(reference, index, namespaceParts, fullNames, shortCandidates, nodes);
        if (target >= 0 && target != index) {
          dependencies.insert(target);
          continue;
        }
        if (reference.size() >= 3 && seenUnresolved.insert({index, reference}).second) {
          UnresolvedInfo& entry = unresolved[reference];
          ++entry.count;
          ++unresolvedTotal;
          if (entry.sampleFrom.empty()) {
            entry.sampleFrom = nodes[index].info.fullName;
            entry.sampleFile = nodes[index].file;
          }
        }
      }
      nodes[index].dependencies.assign(dependencies.begin(), dependencies.end());
      for (int dependency : nodes[index].dependencies) ++nodes[dependency].indegree;
      edgeCount += nodes[index].dependencies.size();
    }

    // 5. Roots: theorems that no other proof depends on.  Duplicate names are
    //    collapsed to the best declaration.
    std::vector<int> roots;
    const std::string requested = pp::Get_OptionValue(context.options, "roots", "");
    for (const auto& name : Split_Options(requested)) {
      const int target = Resolve_Name(name, -1, {}, fullNames, shortCandidates, nodes);
      if (target >= 0) roots.push_back(target);
    }
    const bool explicitRoots = !roots.empty();
    if (roots.empty()) {
      std::map<std::string, int> chosen;
      for (int index = 0; index < static_cast<int>(nodes.size()); ++index) {
        if (pp::Get_LeanKindSuffix(nodes[index].info.kind) != "Theorem") continue;
        if (nodes[index].indegree != 0) continue;
        auto found = chosen.find(nodes[index].info.fullName);
        if (found == chosen.end() ||
            Better_Declaration(index, found->second, nodes)) {
          chosen[nodes[index].info.fullName] = index;
        }
      }
      for (const auto& entry : chosen) roots.push_back(entry.second);
    }
    std::map<int, TraceStats> traceStats;
    for (int root : roots) traceStats[root] = Trace_From(root, nodes);
    std::sort(roots.begin(), roots.end(), [&](int left, int right) {
      const TraceStats& a = traceStats[left];
      const TraceStats& b = traceStats[right];
      if (a.reachable != b.reachable) return a.reachable > b.reachable;
      if (a.maxDepth != b.maxDepth) return a.maxDepth > b.maxDepth;
      if (nodes[left].file != nodes[right].file) return nodes[left].file < nodes[right].file;
      return nodes[left].info.span.begin.offset < nodes[right].info.span.begin.offset;
    });
    if (static_cast<int>(roots.size()) > limit) roots.resize(static_cast<std::size_t>(limit));

    std::string overview;
    overview += "- " +
                pp::Message("proof_chain.overview.declarations", {std::to_string(nodes.size())}) +
                "\n";
    overview += "- " +
                pp::Message("proof_chain.overview.dependencies", {std::to_string(edgeCount)}) + "\n";
    overview += "- " + pp::Message(explicitRoots ? "proof_chain.overview.roots.explicit"
                                                 : "proof_chain.overview.roots.auto",
                                   {std::to_string(roots.size())}) +
                "\n";
    overview += "- " +
                pp::Message("proof_chain.overview.unresolved",
                            {std::to_string(unresolvedTotal), std::to_string(unresolved.size())}) +
                "\n";
    overview += "## " + pp::Message("proof_chain.overview.heading") + "\n\n";
    overview += pp::Message("proof_chain.overview.direction") + "\n\n";
    overview += "1. " + pp::Message("proof_chain.overview.item1") + "\n";
    overview += "2. " + pp::Message("proof_chain.overview.item2") + "\n";
    overview += "3. " + pp::Message("proof_chain.overview.item3") + "\n";
    overview += "4. " + pp::Message("proof_chain.overview.item4") + "\n";
    overview += "5. " + pp::Message("proof_chain.overview.item5") + "\n";
    overview += "6. " + pp::Message("proof_chain.overview.item6") + "\n";
    overview += "7. " + pp::Message("proof_chain.overview.item7") + "\n\n";
    overview += pp::Message("proof_chain.overview.limit") + "\n";

    std::string error;
    if (!context.report->Set_Content(context.reportNode, overview, error)) {
      result.ok = false;
      pp::Diagnostic diagnostic;
      diagnostic.severity = pp::Severity::Error;
      diagnostic.code = "report.write-failed";
      diagnostic.message = error;
      result.diagnostics.push_back(std::move(diagnostic));
      return result;
    }

    std::string rootsTable = "| " + pp::Message("proof_chain.roots.table.root") + " | " +
                             pp::Message("proof_chain.roots.table.file") + " | " +
                             pp::Message("proof_chain.roots.table.line") + " | " +
                             pp::Message("proof_chain.roots.table.proof") + " | " +
                             pp::Message("proof_chain.roots.table.direct") + " | " +
                             pp::Message("proof_chain.roots.table.reachable") + " | " +
                             pp::Message("proof_chain.roots.table.depth") + " | " +
                             pp::Message("proof_chain.roots.table.cycle") + " |\n" +
                             "| --- | --- | --- | --- | --- | --- | --- | --- |\n";
    for (int root : roots) {
      const TraceStats& stats = traceStats[root];
      rootsTable += "| " + Escape_Cell(nodes[root].info.fullName) + " | " +
                    Escape_Cell(nodes[root].file) + " | " +
                    std::to_string(nodes[root].info.span.begin.line) + " | " +
                    pp::Message(nodes[root].sorryProof ? "proof_chain.proof.sorry"
                                                       : "proof_chain.proof.real") +
                    " | " + std::to_string(nodes[root].dependencies.size()) + " | " +
                    std::to_string(stats.reachable) + " | " + std::to_string(stats.maxDepth) +
                    " | " + pp::Message(stats.cycle ? "proof_chain.yes" : "proof_chain.no") + " |\n";
    }
    pp::ReportNodeId rootsNode = pp::kInvalidReportNode;
    const std::string rootsDescription = pp::Message("proof_chain.roots.description");
    if (!context.report->Create_Node(context.reportNode, "roots",
                                     pp::Message("proof_chain.roots.title"), rootsNode,
                                     error) ||
        !context.report->Set_Content(rootsNode, rootsDescription + "\n\n" + rootsTable, error)) {
      result.ok = false;
      pp::Diagnostic diagnostic;
      diagnostic.severity = pp::Severity::Error;
      diagnostic.code = "report.write-failed";
      diagnostic.message = error;
      result.diagnostics.push_back(std::move(diagnostic));
      return result;
    }

    std::string unresolvedTable;
    const std::string unresolvedDescription = pp::Message("proof_chain.unresolved.description");
    if (unresolved.empty()) {
      unresolvedTable =
          unresolvedDescription + "\n\n" + pp::Message("proof_chain.unresolved.empty") + "\n";
    } else {
      std::vector<std::pair<std::string, UnresolvedInfo>> rows(unresolved.begin(),
                                                               unresolved.end());
      std::sort(rows.begin(), rows.end(),
                [](const std::pair<std::string, UnresolvedInfo>& left,
                   const std::pair<std::string, UnresolvedInfo>& right) {
                  if (left.second.count != right.second.count) {
                    return left.second.count > right.second.count;
                  }
                  return left.first < right.first;
                });
      unresolvedTable =
          unresolvedDescription + "\n\n" + "| " +
          pp::Message("proof_chain.unresolved.table.reference") +
          " | " + pp::Message("proof_chain.unresolved.table.count") + " | " +
          pp::Message("proof_chain.unresolved.table.example") + " | " +
          pp::Message("proof_chain.unresolved.table.file") + " |\n" +
          "| --- | --- | --- | --- |\n";
      const std::size_t count = std::min<std::size_t>(
          rows.size(), static_cast<std::size_t>(unresolvedLimit));
      for (std::size_t index = 0; index < count; ++index) {
        const auto& row = rows[index];
        unresolvedTable += "| " + Escape_Cell(row.first) + " | " +
                           std::to_string(row.second.count) + " | " +
                           Escape_Cell(row.second.sampleFrom) + " | " +
                           Escape_Cell(row.second.sampleFile) + " |\n";
      }
    }
    pp::ReportNodeId unresolvedNode = pp::kInvalidReportNode;
    if (!context.report->Create_Node(context.reportNode, "unresolved",
                                     pp::Message("proof_chain.unresolved.title"), unresolvedNode,
                                     error) ||
        !context.report->Set_Content(unresolvedNode, unresolvedTable, error)) {
      result.ok = false;
      pp::Diagnostic diagnostic;
      diagnostic.severity = pp::Severity::Error;
      diagnostic.code = "report.write-failed";
      diagnostic.message = error;
      result.diagnostics.push_back(std::move(diagnostic));
      return result;
    }

    // Diameter chapter: one section per root, filled while the graphs are built.
    pp::ReportNodeId diameterNode = pp::kInvalidReportNode;
    if (!roots.empty() &&
        !context.report->Create_Node(context.reportNode, "diameter",
                                     pp::Message("proof_chain.diameter.title"), diameterNode,
                                     error)) {
      result.ok = false;
      pp::Diagnostic diagnostic;
      diagnostic.severity = pp::Severity::Error;
      diagnostic.code = "report.write-failed";
      diagnostic.message = error;
      result.diagnostics.push_back(std::move(diagnostic));
      return result;
    }

    // One Sigma graph per root.  Each graph contains the root's complete
    // reachable closure (no depth limit); declarations shared by several roots
    // are expanded again in each graph.  Cycles are detected with SCCs.
    std::vector<int> componentSizes;
    const std::vector<int> component = Compute_Scc(nodes, componentSizes);
    std::string diameterTable;
    std::string diameterSections;
    std::string diameterPayload = "{\"roots\":[";
    bool firstDiameterRoot = true;
    std::set<int> usedNodes;
    for (std::size_t rootIndex = 0; rootIndex < roots.size(); ++rootIndex) {
      const int root = roots[rootIndex];
      std::vector<char> included(nodes.size(), 0);
      std::vector<int> pending{root};
      included[root] = 1;
      while (!pending.empty()) {
        const int node = pending.back();
        pending.pop_back();
        for (int dependency : nodes[node].dependencies) {
          if (included[dependency]) continue;
          included[dependency] = 1;
          pending.push_back(dependency);
        }
      }

      std::vector<int> order;
      std::map<int, int> localId;
      for (int index = 0; index < static_cast<int>(nodes.size()); ++index) {
        if (!included[index]) continue;
        localId[index] = static_cast<int>(order.size());
        order.push_back(index);
      }

      // Layers are BFS distances from the root over proof dependencies.  The
      // theorem (distance 0) sits on the right; the farthest declarations (the
      // most basic ones) sit on the left.  Cycles are harmless for BFS.
      std::vector<int> distance(nodes.size(), -1);
      std::vector<int> parent(nodes.size(), -1);
      std::vector<int> queue;
      queue.push_back(root);
      distance[static_cast<std::size_t>(root)] = 0;
      for (std::size_t head = 0; head < queue.size(); ++head) {
        const int node = queue[head];
        for (int dependency : nodes[node].dependencies) {
          if (!included[dependency] || distance[static_cast<std::size_t>(dependency)] >= 0) {
            continue;
          }
          distance[static_cast<std::size_t>(dependency)] =
              distance[static_cast<std::size_t>(node)] + 1;
          parent[static_cast<std::size_t>(dependency)] = node;
          queue.push_back(dependency);
        }
      }
      int maxDistance = 0;
      int deepest = root;
      for (int index : order) {
        const int value = distance[static_cast<std::size_t>(index)];
        if (value > maxDistance) {
          maxDistance = value;
          deepest = index;
        }
      }
      // 直径 = 到 root 的最长最短路径；沿 BFS 父指针还原完整链路（基础 → 最终）。
      std::vector<int> diameterPath;
      for (int current = deepest; current >= 0;
           current = parent[static_cast<std::size_t>(current)]) {
        diameterPath.push_back(current);
        if (current == root) break;
      }
      std::vector<int> layer(nodes.size(), 0);
      for (int index : order) {
        layer[static_cast<std::size_t>(index)] =
            maxDistance - distance[static_cast<std::size_t>(index)];
      }

      std::string payload = "{\"nodes\":[";
      bool firstNode = true;
      for (int index : order) {
        const int comp = component[index];
        const bool cycle = componentSizes[static_cast<std::size_t>(comp)] > 1;
        if (!firstNode) payload.push_back(',');
        firstNode = false;
        payload += "{\"id\":\"n" + std::to_string(localId[index]) + "\",\"label\":\"" +
                   Escape_Json_Label(nodes[index].info.fullName) + "\",\"cycle\":" +
                   (cycle ? "true" : "false") + ",\"layer\":" +
                   std::to_string(layer[static_cast<std::size_t>(index)]) + ",\"code\":\"c" +
                   std::to_string(index) + "\"}";
        usedNodes.insert(index);
      }
      payload += "],\"edges\":[";
      bool firstEdge = true;
      std::uint64_t graphEdgeCount = 0;
      for (int index : order) {
        for (int dependency : nodes[index].dependencies) {
          if (!included[dependency]) continue;
          // Dependency first: arrows point from the used declaration to its user.
          if (!firstEdge) payload.push_back(',');
          firstEdge = false;
          payload += "[\"n" + std::to_string(localId[dependency]) + "\",\"n" +
                     std::to_string(localId[index]) + "\"]";
          ++graphEdgeCount;
        }
      }
      payload += "]}";

      // ---- 全图分析：入度 / 出度 Top 10 ----
      // 边方向为「被用者 → 使用者」：inDegree 是该声明的证明体直接引用的
      // 项目内声明数，outDegree 是有多少声明的证明体直接引用了它。
      std::vector<int> inDegree(nodes.size(), 0);
      std::vector<int> outDegree(nodes.size(), 0);
      for (int index : order) {
        for (int dependency : nodes[index].dependencies) {
          if (!included[dependency]) continue;
          ++inDegree[index];
          ++outDegree[dependency];
        }
      }

      // 直径数据进入单独的 diameter 章节；这里就是到 root 的最长最短路径，
      // 由前面的 BFS 距离与父指针直接得到。
      const int diameter = maxDistance;
      char graphName[32] = {};
      std::snprintf(graphName, sizeof(graphName), "graph-%02zu", rootIndex + 1);
      diameterTable += "| " + Escape_Cell(nodes[root].info.fullName) + " | `" +
                       std::string(graphName) + "` | " + std::to_string(order.size()) + " | " +
                       std::to_string(diameter) + " | `" +
                       Escape_Cell(nodes[deepest].info.fullName) + "` |\n";
      diameterSections += "## " + nodes[root].info.fullName + "\n\n";
      diameterSections +=
          "- " + pp::Message("proof_chain.diameter.section.graph",
                             {std::string(graphName), std::to_string(order.size()),
                              std::to_string(graphEdgeCount)}) +
          "\n";
      diameterSections += "- " + pp::Message("proof_chain.diameter.section.diameter",
                                             {std::to_string(diameter)}) +
                          "\n";
      diameterSections +=
          "- " + pp::Message("proof_chain.diameter.section.deepest",
                             {nodes[deepest].info.fullName, nodes[deepest].file,
                              std::to_string(nodes[deepest].info.span.begin.line)}) +
          "\n";
      diameterSections += "- " + pp::Message("proof_chain.diameter.section.chain",
                                             {std::to_string(diameterPath.size())}) +
                          "\n\n";
      for (std::size_t step = 0; step < diameterPath.size(); ++step) {
        const int node = diameterPath[step];
        diameterSections += std::to_string(step + 1) + ". `" + nodes[node].info.fullName +
                            "` — " + nodes[node].file + ":" +
                            std::to_string(nodes[node].info.span.begin.line) + "\n";
      }
      diameterSections += "\n";

      if (!firstDiameterRoot) diameterPayload += ",";
      firstDiameterRoot = false;
      diameterPayload += "{\"root\":\"" + Escape_Json_Label(nodes[root].info.fullName) +
                         "\",\"graph\":\"" + std::string(graphName) + "\",\"diameter\":" +
                         std::to_string(diameter) + ",\"chain\":[";
      for (std::size_t step = 0; step < diameterPath.size(); ++step) {
        if (step) diameterPayload += ",";
        const int node = diameterPath[step];
        diameterPayload += "{\"id\":\"c" + std::to_string(node) + "\",\"code\":\"c" +
                           std::to_string(node) + "\",\"name\":\"" +
                           Escape_Json_Label(nodes[node].info.fullName) + "\",\"file\":\"" +
                           Escape_Json_Label(nodes[node].file) + "\",\"line\":" +
                           std::to_string(nodes[node].info.span.begin.line) + "}";
      }
      diameterPayload += "]}";

      auto collect_top = [&](const std::vector<int>& degree) {
        std::vector<int> ranked = order;
        std::sort(ranked.begin(), ranked.end(), [&](int left, int right) {
          if (degree[left] != degree[right]) return degree[left] > degree[right];
          if (nodes[left].info.fullName != nodes[right].info.fullName) {
            return nodes[left].info.fullName < nodes[right].info.fullName;
          }
          return left < right;
        });
        if (ranked.size() > static_cast<std::size_t>(kGraphTop)) {
          ranked.resize(static_cast<std::size_t>(kGraphTop));
        }
        return ranked;
      };
      const std::vector<int> inTop = collect_top(inDegree);
      const std::vector<int> outTop = collect_top(outDegree);

      auto degree_row = [&](int position, int node, int value) {
        return "| " + std::to_string(position) + " | [" +
               Escape_Cell(nodes[node].info.fullName) + "](#n" +
               std::to_string(localId[node]) + ") | " + std::to_string(value) + " | " +
               Escape_Cell(nodes[node].file) + " |\n";
      };

      std::string analysis;
      analysis += "### " + pp::Message("proof_chain.graph.analysis.title") + "\n\n";
      analysis += "- " + pp::Message("proof_chain.graph.analysis.nodes",
                                     {std::to_string(order.size()),
                                      std::to_string(graphEdgeCount)}) +
                  "\n";
      if (!inTop.empty() || !outTop.empty()) {
        analysis += "- ";
        if (!inTop.empty()) {
          analysis += pp::Message(
              "proof_chain.graph.analysis.max_in",
              {std::to_string(inDegree[inTop.front()]), nodes[inTop.front()].info.fullName});
        }
        if (!outTop.empty()) {
          analysis += pp::Message(
              "proof_chain.graph.analysis.max_out",
              {std::to_string(outDegree[outTop.front()]), nodes[outTop.front()].info.fullName});
        }
        analysis += "\n";
      }
      analysis += "\n" + pp::Message("proof_chain.graph.analysis.explanation") + "\n\n";

      analysis += pp::Message("proof_chain.graph.analysis.in_top",
                              {std::to_string(inTop.size())}) +
                  "\n\n";
      analysis += "| " + pp::Message("proof_chain.graph.analysis.table.rank") + " | " +
                  pp::Message("proof_chain.graph.analysis.table.declaration") + " | " +
                  pp::Message("proof_chain.graph.analysis.table.in_degree") + " | " +
                  pp::Message("proof_chain.graph.analysis.table.file") + " |\n" +
                  "| --- | --- | --- | --- |\n";
      for (std::size_t index = 0; index < inTop.size(); ++index) {
        analysis += degree_row(static_cast<int>(index) + 1, inTop[index], inDegree[inTop[index]]);
      }
      analysis += "\n" +
                  pp::Message("proof_chain.graph.analysis.out_top",
                              {std::to_string(outTop.size())}) +
                  "\n\n" + "| " + pp::Message("proof_chain.graph.analysis.table.rank") + " | " +
                  pp::Message("proof_chain.graph.analysis.table.declaration") + " | " +
                  pp::Message("proof_chain.graph.analysis.table.out_degree") + " | " +
                  pp::Message("proof_chain.graph.analysis.table.file") + " |\n" +
                  "| --- | --- | --- | --- |\n";
      for (std::size_t index = 0; index < outTop.size(); ++index) {
        analysis += degree_row(static_cast<int>(index) + 1, outTop[index], outDegree[outTop[index]]);
      }
      analysis += "\n";

      std::string graphContent =
          pp::Message("proof_chain.graph.content",
                      {std::to_string(order.size()), std::to_string(graphEdgeCount)}) +
          "\n\n" + pp::Message("proof_chain.graph.interaction") + "\n\n" + analysis +
          "```sigma\n" + payload + "\n```\n";
      char name[32] = {};
      std::snprintf(name, sizeof(name), "graph-%02zu", rootIndex + 1);
      pp::ReportNodeId graphNode = pp::kInvalidReportNode;
      if (!context.report->Create_Node(context.reportNode, name, nodes[root].info.fullName,
                                       graphNode, error) ||
          !context.report->Set_Content(graphNode, graphContent, error)) {
        result.ok = false;
        pp::Diagnostic diagnostic;
        diagnostic.severity = pp::Severity::Error;
        diagnostic.code = "report.write-failed";
        diagnostic.message = error;
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
      }
    }

    if (diameterNode != pp::kInvalidReportNode) {
      diameterPayload += "]}";
      std::string diameterContent = pp::Message("proof_chain.diameter.description") + "\n\n" +
                                    pp::Message("proof_chain.diameter.interaction") + "\n\n";
      diameterContent += "```diameter\n" + diameterPayload + "\n```\n\n";
      diameterContent += "### " + pp::Message("proof_chain.diameter.table.heading") + "\n\n";
      diameterContent += "| " + pp::Message("proof_chain.diameter.table.root") + " | " +
                         pp::Message("proof_chain.diameter.table.graph") + " | " +
                         pp::Message("proof_chain.diameter.table.declarations") + " | " +
                         pp::Message("proof_chain.diameter.table.diameter") + " | " +
                         pp::Message("proof_chain.diameter.table.deepest") + " |\n" +
                         "| --- | --- | --- | --- | --- |\n";
      diameterContent += diameterTable;
      diameterContent += "\n";
      if (!context.report->Set_Content(diameterNode, diameterContent, error)) {
        result.ok = false;
        pp::Diagnostic diagnostic;
        diagnostic.severity = pp::Severity::Error;
        diagnostic.code = "report.write-failed";
        diagnostic.message = error;
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
      }
      if (!diameterSections.empty()) {
        pp::ReportNodeId chainsNode = pp::kInvalidReportNode;
        const std::string chainsDescription = pp::Message("proof_chain.diameter.chains.description");
        if (!context.report->Create_Node(context.reportNode, "_diameter_chains",
                                         pp::Message("proof_chain.diameter.chains.title"), chainsNode,
                                         error) ||
            !context.report->Set_Content(chainsNode,
                                         chainsDescription + "\n\n" + diameterSections, error)) {
          result.ok = false;
          pp::Diagnostic diagnostic;
          diagnostic.severity = pp::Severity::Error;
          diagnostic.code = "report.write-failed";
          diagnostic.message = error;
          result.diagnostics.push_back(std::move(diagnostic));
          return result;
        }
      }
    }

    // Hidden node: the HTML exporter turns each fence into code/<id>.js and
    // loads it only when the user selects the matching node.
    std::string sources;
    for (int index : usedNodes) {
      const std::string& text = code_of(index);
      if (text.empty()) continue;
      sources += "```code-file\n";
      sources += "id c" + std::to_string(index) + "\n";
      sources += "file " + nodes[index].file + "\n";
      sources += "line " + std::to_string(nodes[index].info.span.begin.line) + "\n";
      sources += "text " + Encode_Base64(text) + "\n";
      sources += "```\n";
    }
    if (!sources.empty()) {
      pp::ReportNodeId sourcesNode = pp::kInvalidReportNode;
      const std::string sourcesDescription = pp::Message("proof_chain.sources.description");
      if (!context.report->Create_Node(context.reportNode, "_sources",
                                       pp::Message("proof_chain.sources.title"), sourcesNode,
                                       error) ||
          !context.report->Set_Content(
              sourcesNode, sourcesDescription + "\n\n" + sources, error)) {
        result.ok = false;
        pp::Diagnostic diagnostic;
        diagnostic.severity = pp::Severity::Error;
        diagnostic.code = "report.write-failed";
        diagnostic.message = error;
        result.diagnostics.push_back(std::move(diagnostic));
        return result;
      }
    }
    return result;
  }
};

void* New_Evaluator(const pp::Options&) { return new ProofChainEvaluator(); }
void Remove_Evaluator(void* instance) { delete static_cast<ProofChainEvaluator*>(instance); }

}  // namespace

POSTPROVER_DECLARE_PLUGIN(postprover_plugin_descriptor, "evaluator", "Lean Proof Chains", "1.0.0",
                         &New_Evaluator, &Remove_Evaluator)
