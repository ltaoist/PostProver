#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "core/report_writer.h"
#include "postprover/report_tree.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

std::string Read_TextFile(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  return buffer.str();
}

postprover::ReportTree Build_Tree() {
  postprover::ReportTree tree;
  std::string error;
  tree.Begin_Transaction("summary", error);
  tree.Set_Content(tree.Get_Root(),
                   "# Overview\n\n- alpha\n- beta\n\n```text\nhello <world>\n```", error);
  postprover::ReportNodeId table = postprover::kInvalidReportNode;
  tree.Create_Node(tree.Get_Root(), "table", "Kinds", table, error);
  tree.Set_Content(table, "| kind | count |\n| --- | --- |\n| def | 3 |", error);
  tree.Commit(error);
  return tree;
}

}  // namespace

TEST(ReportWriter_FormatNamesAndExtensions) {
  postprover::ReportFormat format = postprover::ReportFormat::Json;
  CHECK(postprover::ConvertFrom_ReportFormat("json", format));
  CHECK(format == postprover::ReportFormat::Json);
  CHECK(postprover::ConvertFrom_ReportFormat("HTML", format));
  CHECK(format == postprover::ReportFormat::Html);
  CHECK(postprover::ConvertFrom_ReportFormat("htm", format));
  CHECK(format == postprover::ReportFormat::Html);
  CHECK(postprover::ConvertFrom_ReportFormat("Markdown", format));
  CHECK(format == postprover::ReportFormat::Markdown);
  CHECK(postprover::ConvertFrom_ReportFormat("md", format));
  CHECK(format == postprover::ReportFormat::Markdown);
  CHECK(!postprover::ConvertFrom_ReportFormat("pdf", format));

  CHECK_EQ(std::string(postprover::Get_ReportFormatName(postprover::ReportFormat::Markdown)),
           std::string("markdown"));
  CHECK_EQ(std::string(postprover::Get_ReportExtension(postprover::ReportFormat::Json)),
           std::string(".json"));
  CHECK_EQ(std::string(postprover::Get_ReportExtension(postprover::ReportFormat::Html)),
           std::string(".html"));
  CHECK_EQ(std::string(postprover::Get_ReportExtension(postprover::ReportFormat::Markdown)),
           std::string(".md"));
}

TEST(ReportWriter_HtmlRendersMarkdownAndEscapes) {
  const postprover::ReportTree tree = Build_Tree();
  const std::string html = postprover::Render_Report(tree, postprover::ReportFormat::Html);

  CHECK(html.rfind("<!DOCTYPE html>", 0) == 0);
  CHECK(html.find("</html>") != std::string::npos);
  CHECK(html.find("Kinds") != std::string::npos);
  CHECK(html.find("<table>") != std::string::npos);
  CHECK(html.find("<li>alpha</li>") != std::string::npos);
  CHECK(html.find("hello &lt;world&gt;") != std::string::npos);
  CHECK(html.find("<script") == std::string::npos);
}

TEST(ReportWriter_MarkdownKeepsTreeStructure) {
  const postprover::ReportTree tree = Build_Tree();
  const std::string markdown = postprover::Render_Report(tree, postprover::ReportFormat::Markdown);

  CHECK(markdown.rfind("# report", 0) == 0);
  CHECK(markdown.find("## Kinds") != std::string::npos);
  CHECK(markdown.find("| def | 3 |") != std::string::npos);
  CHECK(markdown.find("- alpha") != std::string::npos);
  CHECK(markdown.find("```text") != std::string::npos);
}

TEST(ReportWriter_JsonPrintsTheTree) {
  const postprover::ReportTree tree = Build_Tree();
  const std::string json = postprover::Render_Report(tree, postprover::ReportFormat::Json);

  CHECK(json.find("\"name\": \"report\"") != std::string::npos);
  CHECK(json.find("\"name\": \"table\"") != std::string::npos);
  CHECK(json.find("\"title\": \"Kinds\"") != std::string::npos);
  CHECK(json.find("\"content\":") != std::string::npos);
  CHECK(json.find("\"children\":") != std::string::npos);
  CHECK(json.find("postprover.report.v1") == std::string::npos);
}

TEST(ReportWriter_EmptyTreeRenders) {
  postprover::ReportTree tree;
  const std::string json = postprover::Render_Report(tree, postprover::ReportFormat::Json);
  CHECK(json.find("\"children\": []") != std::string::npos);

  const std::string html = postprover::Render_Report(tree, postprover::ReportFormat::Html);
  CHECK(html.find("report") != std::string::npos);

  const std::string markdown = postprover::Render_Report(tree, postprover::ReportFormat::Markdown);
  CHECK(markdown.rfind("# report", 0) == 0);
}

TEST(ReportWriter_SigmaGraphAndAssets) {
  postprover::ReportTree tree;
  std::string error;
  CHECK(tree.Begin_Transaction("proof", error));
  CHECK(tree.Set_Content(
      tree.Get_Root(),
      "```sigma\n{\"nodes\":[{\"id\":\"a\",\"label\":\"A\",\"cycle\":false}],\"edges\":[]}\n```\n",
      error));
  CHECK(tree.Commit(error));

  const std::string single = postprover::Render_Report(tree, postprover::ReportFormat::Html);
  CHECK(single.find("<div class=\"sigma-graph\">") != std::string::npos);

  const fs::path directory = fs::temp_directory_path() / "postprover_report_sigma";
  const fs::path assets = fs::temp_directory_path() / "postprover_report_assets";
  std::error_code ec;
  fs::remove_all(directory, ec);
  fs::remove_all(assets, ec);
  fs::create_directories(assets, ec);
  {
    std::ofstream graphology(assets / "graphology.umd.min.js", std::ios::binary);
    graphology << "// graphology";
    std::ofstream sigma(assets / "sigma.min.js", std::ios::binary);
    sigma << "// sigma";
  }

  CHECK(postprover::Write_HtmlReport(tree, directory, error, assets));
  CHECK(fs::exists(directory / "graphology.umd.min.js"));
  CHECK(fs::exists(directory / "sigma.min.js"));
  const std::string index = Read_TextFile(directory / "index.html");
  CHECK(index.find("src=\"sigma.min.js\"") != std::string::npos);
  CHECK(index.find("src=\"graphology.umd.min.js\"") != std::string::npos);
}

TEST(ReportWriter_LazyCodeFilesFromHiddenNode) {
  postprover::ReportTree tree;
  std::string error;
  CHECK(tree.Begin_Transaction("proof", error));
  CHECK(tree.Set_Content(tree.Get_Root(), "root", error));
  postprover::ReportNodeId graph = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "graph-01", "Graph", graph, error));
  CHECK(tree.Set_Content(graph, "```sigma\n{\"nodes\":[],\"edges\":[]}\n```\n", error));
  postprover::ReportNodeId sources = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "_sources", "Sources", sources, error));
  CHECK(tree.Set_Content(
      sources,
      "```code-file\nid c0\nfile Foo.lean\nline 3\n"
      "text ZGVmIGZvbyA6PSAxCmxpbmUyCg==\n```\n",
      error));
  CHECK(tree.Commit(error));

  const fs::path directory = fs::temp_directory_path() / "postprover_report_codes";
  std::error_code ec;
  fs::remove_all(directory, ec);
  CHECK(postprover::Write_HtmlReport(tree, directory, error));
  CHECK(fs::exists(directory / "0001-graph-01.html"));
  CHECK(!fs::exists(directory / "0001-sources.html"));
  CHECK(fs::exists(directory / "code" / "c0.js"));
  const std::string asset = Read_TextFile(directory / "code" / "c0.js");
  CHECK(asset.find("def foo := 1") != std::string::npos);
  CHECK(asset.find("line2") != std::string::npos);
  CHECK(asset.find("Foo.lean") != std::string::npos);

  const std::string index = Read_TextFile(directory / "index.html");
  CHECK(index.find("Sources") == std::string::npos);

  const std::string json = postprover::Render_Report(tree, postprover::ReportFormat::Json);
  CHECK(json.find("code-file") == std::string::npos);
  const std::string markdown =
      postprover::Render_Report(tree, postprover::ReportFormat::Markdown);
  CHECK(markdown.find("code-file") == std::string::npos);
}

TEST(ReportWriter_HtmlExportCreatesNavigableFolder) {
  const postprover::ReportTree tree = Build_Tree();
  const fs::path directory = fs::temp_directory_path() / "postprover_report_html_folder";
  std::error_code ec;
  fs::remove_all(directory, ec);

  std::string error;
  CHECK(postprover::Write_HtmlReport(tree, directory, error));
  CHECK(fs::exists(directory / "index.html"));
  CHECK(fs::exists(directory / "style.css"));

  std::size_t pageCount = 0;
  for (fs::directory_iterator iterator(directory, ec), end; !ec && iterator != end;
       iterator.increment(ec)) {
    if (iterator->path().extension() == ".html") ++pageCount;
  }
  CHECK_EQ(pageCount, std::size_t{2});

  const std::string index = Read_TextFile(directory / "index.html");
  CHECK(index.find("Contents") != std::string::npos);
  CHECK(index.find("0001-table.html") != std::string::npos);

  const std::string table = Read_TextFile(directory / "0001-table.html");
  CHECK(table.find("Kinds") != std::string::npos);
  CHECK(table.find("<td>def</td>") != std::string::npos);
  CHECK(table.find("<td>3</td>") != std::string::npos);
  CHECK(table.find(">Home<") != std::string::npos);
  CHECK(table.find(">Prev<") != std::string::npos);
  CHECK(table.find(">Up<") != std::string::npos);
  CHECK(table.find("data-i18n=\"html.next\"") != std::string::npos);
}
