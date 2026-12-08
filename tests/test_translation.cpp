#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "core/report_writer.h"
#include "postprover/report_tree.h"
#include "postprover/translation.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

std::shared_ptr<postprover::TranslationSet> Load_Translations(
    const std::vector<std::string>& languages) {
  std::string error;
  const fs::path directory = fs::u8path(POSTPROVER_SOURCE_DIR) / "res" / "locale";
  std::shared_ptr<postprover::TranslationSet> translations =
      postprover::TranslationSet::Load(directory, languages, error);
  CHECK(translations != nullptr);
  return translations;
}

std::string Read_TextFile(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  return buffer.str();
}

postprover::ReportTree Build_Tree() {
  postprover::ReportTree tree;
  std::string error;
  tree.Begin_Transaction("test", error);
  tree.Set_Title(tree.Get_Root(), postprover::Message("evaluator.proof_chain.title"), error);
  tree.Set_Content(tree.Get_Root(),
                   postprover::Message("proof_chain.overview.declarations", {"7"}), error);
  tree.Commit(error);
  return tree;
}

}  // namespace

TEST(Translation_IniLookupFallbackAndInterpolation) {
  const auto translations = Load_Translations({"zh-CN", "en-US"});
  if (!translations) return;

  const postprover::Translator& zh = translations->Get_Translator("zh-CN");
  const postprover::Translator& en = translations->Get_Translator("en-US");

  CHECK_EQ(zh.Tr("file_overview.overview.files", {"3"}), std::string("文件：3"));
  CHECK_EQ(en.Tr("report.summary.task", {"demo"}), std::string("task: demo"));
  CHECK_EQ(zh.Tr("missing.key"), std::string("missing.key"));
  CHECK(zh.Test_HasKey("html.home"));
  CHECK(!zh.Test_HasKey("missing.key"));
}

TEST(Translation_MessageTokensRoundTrip) {
  const std::string token =
      postprover::Message("test.key", {"a~b", "c}d", "e\\f", std::string()});
  postprover::MessageToken parsed;
  CHECK(postprover::Parse_MessageToken(token, 0, parsed));
  CHECK_EQ(parsed.key, std::string("test.key"));
  CHECK_EQ(parsed.args.size(), static_cast<std::size_t>(4));
  if (parsed.args.size() != 4) return;
  CHECK_EQ(parsed.args[0], std::string("a~b"));
  CHECK_EQ(parsed.args[1], std::string("c}d"));
  CHECK_EQ(parsed.args[2], std::string("e\\f"));
  CHECK_EQ(parsed.args[3], std::string());

  const auto translations = Load_Translations({"zh-CN"});
  if (!translations) return;
  const std::string resolved = postprover::Resolve_MessageText(
      "x {{report.files.title}} y", translations->Get_Translator("zh-CN"));
  CHECK_EQ(resolved, std::string("x 文件 y"));
}

TEST(Translation_ReportRenderingUsesSelectedLanguage) {
  const auto translations = Load_Translations({"zh-CN", "en-US"});
  if (!translations) return;
  const postprover::ReportTree tree = Build_Tree();

  postprover::ReportRenderOptions zhOptions;
  zhOptions.translations = translations.get();
  zhOptions.language = "zh-CN";
  const std::string markdown =
      postprover::Render_Report(tree, postprover::ReportFormat::Markdown, zhOptions);
  CHECK(markdown.find("# Lean 证明链") != std::string::npos);
  CHECK(markdown.find("声明：7") != std::string::npos);
  CHECK(markdown.find("{{") == std::string::npos);

  postprover::ReportRenderOptions enOptions;
  enOptions.translations = translations.get();
  enOptions.language = "en-US";
  const std::string html =
      postprover::Render_Report(tree, postprover::ReportFormat::Html, enOptions);
  CHECK(html.find("data-i18n=\"evaluator.proof_chain.title\"") != std::string::npos);
  CHECK(html.find(">Lean Proof Chains<") != std::string::npos);
  CHECK(html.find("data-i18n=\"proof_chain.overview.declarations\"") != std::string::npos);
  CHECK(html.find("declarations: 7") != std::string::npos);

  const std::string json =
      postprover::Render_Report(tree, postprover::ReportFormat::Json, zhOptions);
  CHECK(json.find("\"title\": \"Lean 证明链\"") != std::string::npos);
  CHECK(json.find("声明：7") != std::string::npos);
}

TEST(Translation_HtmlSwitcherIsOnlyEmittedForMultipleLanguages) {
  const postprover::ReportTree tree = Build_Tree();

  const auto multi = Load_Translations({"zh-CN", "en-US"});
  if (!multi) return;
  const fs::path multiDirectory = fs::temp_directory_path() / "postprover_i18n_multi";
  std::error_code ec;
  fs::remove_all(multiDirectory, ec);
  std::string error;
  CHECK(postprover::Write_HtmlReport(tree, multiDirectory, error, {},
                                     {multi.get(), "zh-CN"}));
  const std::string multiIndex = Read_TextFile(multiDirectory / "index.html");
  CHECK(multiIndex.find("id=\"pp-lang\"") != std::string::npos);
  CHECK(multiIndex.find("\"en-US\":{") != std::string::npos);
  CHECK(multiIndex.find("\"zh-CN\":{") != std::string::npos);
  CHECK(multiIndex.find("data-i18n=\"html.home\"") != std::string::npos);
  CHECK(multiIndex.find(">目录<") != std::string::npos);

  const auto single = Load_Translations({"zh-CN"});
  if (!single) return;
  const fs::path singleDirectory = fs::temp_directory_path() / "postprover_i18n_single";
  fs::remove_all(singleDirectory, ec);
  CHECK(postprover::Write_HtmlReport(tree, singleDirectory, error, {},
                                     {single.get(), "zh-CN"}));
  const std::string singleIndex = Read_TextFile(singleDirectory / "index.html");
  CHECK(singleIndex.find("id=\"pp-lang\"") == std::string::npos);
  CHECK(singleIndex.find("\"zh-CN\":{") != std::string::npos);
}
