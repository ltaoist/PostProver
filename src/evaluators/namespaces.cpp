#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "evaluators/lean_analysis.h"
#include "postprover/ast_view.h"
#include "postprover/plugin.h"
#include "postprover/translation.h"

namespace {

namespace pp = postprover;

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

struct NamespaceStats {
  std::set<std::string> files;
  std::uint64_t declarations = 0;
  std::map<std::string, std::uint64_t> kinds;
};

class NamespaceEvaluator final : public pp::Evaluator {
 public:
  std::string Get_Name() const override { return "Lean Namespaces"; }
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

    std::map<std::string, NamespaceStats> stats;
    std::uint64_t totalDeclarations = 0;
    for (const auto& document : context.documents) {
      if (!document.ok || context.parse == nullptr) continue;
      const pp::LeanFileAnalysis analysis =
          pp::Analyze_LeanFile(pp::AstNodeView(context.parse, document.root));
      for (const auto& declaration : analysis.declarations) {
        const std::string key = declaration.ns.empty() ? std::string("(root)") : declaration.ns;
        NamespaceStats& entry = stats[key];
        entry.files.insert(document.path);
        ++entry.declarations;
        ++entry.kinds[pp::Get_LeanKindSuffix(declaration.kind)];
        ++totalDeclarations;
      }
    }

    std::vector<std::pair<std::string, const NamespaceStats*>> ordered;
    ordered.reserve(stats.size());
    for (const auto& entry : stats) ordered.emplace_back(entry.first, &entry.second);
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
      if (a.second->declarations != b.second->declarations) {
        return a.second->declarations > b.second->declarations;
      }
      return a.first < b.first;
    });

    const std::vector<std::string> kinds = {"Theorem", "Def",  "Structure", "Inductive",
                                            "Instance", "Class", "Abbrev",    "Axiom"};
    std::string table = "| " + pp::Message("namespaces.table.namespace") + " | " +
                        pp::Message("namespaces.table.files") + " | " +
                        pp::Message("namespaces.table.declarations") + " |";
    for (const auto& kind : kinds) table += " " + kind + " |";
    table += "\n| --- | --- | --- |";
    for (std::size_t i = 0; i < kinds.size(); ++i) table += " --- |";
    table.push_back('\n');

    for (const auto& entry : ordered) {
      table += "| " + Escape_Cell(entry.first) + " | " +
               std::to_string(entry.second->files.size()) + " | " +
               std::to_string(entry.second->declarations) + " |";
      for (const auto& kind : kinds) {
        auto found = entry.second->kinds.find(kind);
        table += " " + std::to_string(found != entry.second->kinds.end() ? found->second : 0) + " |";
      }
      table.push_back('\n');
    }

    std::string overview;
    overview += "- " + pp::Message("namespaces.overview.namespaces",
                                   {std::to_string(stats.size())}) +
                "\n";
    overview += "- " +
                pp::Message("namespaces.overview.declarations", {std::to_string(totalDeclarations)}) +
                "\n";
    overview += "- " + pp::Message("namespaces.overview.files",
                                   {std::to_string(context.documents.size())}) +
                "\n";
    overview += "\n" + pp::Message("namespaces.overview.note") + "\n";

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

    pp::ReportNodeId node = pp::kInvalidReportNode;
    const std::string description = pp::Message("namespaces.table.description");
    if (!context.report->Create_Node(context.reportNode, "table",
                                     pp::Message("namespaces.table.title"), node, error) ||
        !context.report->Set_Content(node, description + "\n\n" + table, error)) {
      result.ok = false;
      pp::Diagnostic diagnostic;
      diagnostic.severity = pp::Severity::Error;
      diagnostic.code = "report.write-failed";
      diagnostic.message = error;
      result.diagnostics.push_back(std::move(diagnostic));
    }
    return result;
  }
};

void* New_Evaluator(const pp::Options&) { return new NamespaceEvaluator(); }
void Remove_Evaluator(void* instance) { delete static_cast<NamespaceEvaluator*>(instance); }

}  // namespace

POSTPROVER_DECLARE_PLUGIN(postprover_plugin_descriptor, "evaluator", "Lean Namespaces", "1.0.0",
                         &New_Evaluator, &Remove_Evaluator)
