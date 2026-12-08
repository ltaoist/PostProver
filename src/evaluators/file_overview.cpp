#include <algorithm>
#include <map>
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

std::string Get_TopKinds(const std::map<std::string, std::uint64_t>& kinds, std::size_t limit) {
  std::vector<std::pair<std::string, std::uint64_t>> entries(kinds.begin(), kinds.end());
  std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
    if (a.second != b.second) return a.second > b.second;
    return a.first < b.first;
  });
  if (entries.size() > limit) entries.resize(limit);
  std::string out;
  for (const auto& entry : entries) {
    if (!out.empty()) out += ", ";
    out += entry.first + "×" + std::to_string(entry.second);
  }
  return out;
}

class FileOverviewEvaluator final : public pp::Evaluator {
 public:
  std::string Get_Name() const override { return "Lean File Overview"; }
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

    std::uint64_t totalTokens = 0;
    std::uint64_t totalErrors = 0;
    std::uint64_t totalWarnings = 0;
    std::uint64_t totalDeclarations = 0;
    std::uint64_t totalImports = 0;
    std::uint64_t totalNamespaces = 0;

    std::string table = "| " + pp::Message("file_overview.table.file") + " | " +
                        pp::Message("file_overview.table.tokens") + " | " +
                        pp::Message("file_overview.table.errors") + " | " +
                        pp::Message("file_overview.table.warnings") + " | " +
                        pp::Message("file_overview.table.imports") + " | " +
                        pp::Message("file_overview.table.namespaces") + " | " +
                        pp::Message("file_overview.table.declarations") + " | " +
                        pp::Message("file_overview.table.kinds") + " |\n" +
                        "| --- | --- | --- | --- | --- | --- | --- | --- |\n";
    for (const auto& document : context.documents) {
      pp::LeanFileAnalysis analysis;
      if (document.ok && context.parse != nullptr) {
        analysis = pp::Analyze_LeanFile(pp::AstNodeView(context.parse, document.root));
      }
      std::map<std::string, std::uint64_t> kinds;
      for (const auto& declaration : analysis.declarations) {
        ++kinds[pp::Get_LeanKindSuffix(declaration.kind)];
      }
      table += "| " + Escape_Cell(document.path) + " | " + std::to_string(document.tokenCount) +
               " | " + std::to_string(document.errorCount) + " | " +
               std::to_string(document.warningCount) + " | " +
               std::to_string(analysis.imports.size()) + " | " +
               std::to_string(analysis.namespaces.size()) + " | " +
               std::to_string(analysis.declarations.size()) + " | " + Escape_Cell(Get_TopKinds(kinds, 4)) +
               " |\n";

      totalTokens += document.tokenCount;
      totalErrors += document.errorCount;
      totalWarnings += document.warningCount;
      totalDeclarations += analysis.declarations.size();
      totalImports += analysis.imports.size();
      totalNamespaces += analysis.namespaces.size();
    }

    std::string overview;
    overview += "- " + pp::Message("file_overview.overview.files",
                                   {std::to_string(context.documents.size())}) +
                "\n";
    overview += "- " +
                pp::Message("file_overview.overview.tokens", {std::to_string(totalTokens)}) + "\n";
    overview += "- " + pp::Message("file_overview.overview.declarations",
                                   {std::to_string(totalDeclarations)}) +
                "\n";
    overview += "- " +
                pp::Message("file_overview.overview.imports", {std::to_string(totalImports)}) +
                "\n";
    overview += "- " + pp::Message("file_overview.overview.namespaces",
                                   {std::to_string(totalNamespaces)}) +
                "\n";
    overview += "- " +
                pp::Message("file_overview.overview.errors", {std::to_string(totalErrors)}) + "\n";
    overview += "- " +
                pp::Message("file_overview.overview.warnings", {std::to_string(totalWarnings)}) +
                "\n";
    overview += "\n" + pp::Message("file_overview.overview.note") + "\n";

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

    pp::ReportNodeId perFile = pp::kInvalidReportNode;
    const std::string description = pp::Message("file_overview.per_file.description");
    if (!context.report->Create_Node(context.reportNode, "per-file",
                                     pp::Message("file_overview.per_file.title"), perFile,
                                     error) ||
        !context.report->Set_Content(perFile, description + "\n\n" + table, error)) {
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

void* New_Evaluator(const pp::Options&) { return new FileOverviewEvaluator(); }
void Remove_Evaluator(void* instance) { delete static_cast<FileOverviewEvaluator*>(instance); }

}  // namespace

POSTPROVER_DECLARE_PLUGIN(postprover_plugin_descriptor, "evaluator", "Lean File Overview", "1.0.0",
                         &New_Evaluator, &Remove_Evaluator)
