#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "postprover/config.h"
#include "postprover/runtime.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

fs::path Make_ConfigDirectory(const std::string& name) {
  const fs::path directory = fs::temp_directory_path() / ("postprover_config_" + name);
  std::error_code ec;
  fs::remove_all(directory, ec);
  fs::create_directories(directory, ec);
  return directory;
}

fs::path Write_Config(const std::string& name, const std::string& evaluatorsXml,
                      const std::string& format = {}) {
  const fs::path directory = Make_ConfigDirectory(name);
  std::string taskTag = "  <task id=\"t\" parser=\"lean\" output=\"out.json\"";
  if (!format.empty()) taskTag += " format=\"" + format + "\"";
  taskTag += ">\n";
  const std::string xml =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<postprover version=\"1\">\n"
      "  <plugins>\n"
      "    <plugin id=\"lean\" type=\"parser\" library=\"lean_parser\"/>\n"
      "    <plugin id=\"a\" type=\"evaluator\" library=\"a_evaluator\"/>\n"
      "    <plugin id=\"b\" type=\"evaluator\" library=\"b_evaluator\"/>\n"
      "    <plugin id=\"c\" type=\"evaluator\" library=\"c_evaluator\"/>\n"
      "  </plugins>\n" + taskTag +
      "    <input path=\"sample.lean\"/>\n"
      "    " + evaluatorsXml + "\n"
      "  </task>\n"
      "</postprover>\n";
  const fs::path path = directory / "postprover.xml";
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream << xml;
  return path;
}

postprover::EvaluatorNode Leaf(const std::string& ref) {
  postprover::EvaluatorNode node;
  node.type = postprover::EvaluatorNodeType::Evaluator;
  node.ref = ref;
  return node;
}

bool Test_IdsEqual(const std::vector<std::string>& actual, const std::vector<std::string>& expected) {
  return actual == expected;
}

}  // namespace

TEST(Config_EvaluatorListBecomesSequence) {
  const fs::path path = Write_Config("legacy", "<evaluators>a,b</evaluators>");
  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(loaded.ok);
  CHECK_EQ(loaded.config.tasks.size(), static_cast<std::size_t>(1));
  if (loaded.config.tasks.empty()) return;
  const postprover::EvaluatorNode& tree = loaded.config.tasks[0].evaluators;
  CHECK(tree.type == postprover::EvaluatorNodeType::Sequence);
  CHECK_EQ(tree.children.size(), static_cast<std::size_t>(2));
  CHECK(Test_IdsEqual(postprover::Collect_EvaluatorIds(tree), {"a", "b"}));
}

TEST(Config_BehaviourTreeParsesNestedNodes) {
  const fs::path path = Write_Config(
      "nested",
      "<evaluators>\n"
      "  <sequence name=\"root\">\n"
      "    <evaluator ref=\"a\"/>\n"
      "    <selector>\n"
      "      <evaluator ref=\"b\"/>\n"
      "      <parallel policy=\"any\">\n"
      "        <evaluator ref=\"c\"/>\n"
      "      </parallel>\n"
      "    </selector>\n"
      "  </sequence>\n"
      "</evaluators>");
  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(loaded.ok);
  if (loaded.config.tasks.empty()) return;
  const postprover::EvaluatorNode& root = loaded.config.tasks[0].evaluators;
  CHECK(root.type == postprover::EvaluatorNodeType::Sequence);
  CHECK_EQ(root.name, std::string("root"));
  CHECK_EQ(root.children.size(), static_cast<std::size_t>(2));
  if (root.children.size() != 2) return;
  CHECK(root.children[0].Test_Leaf());
  CHECK_EQ(root.children[0].ref, std::string("a"));
  const postprover::EvaluatorNode& selector = root.children[1];
  CHECK(selector.type == postprover::EvaluatorNodeType::Selector);
  CHECK_EQ(selector.children.size(), static_cast<std::size_t>(2));
  if (selector.children.size() != 2) return;
  const postprover::EvaluatorNode& parallel = selector.children[1];
  CHECK(parallel.type == postprover::EvaluatorNodeType::Parallel);
  CHECK(!parallel.requireAll);
  CHECK(Test_IdsEqual(postprover::Collect_EvaluatorIds(root), {"a", "b", "c"}));
}

TEST(Config_DuplicateEvaluatorLeavesArePruned) {
  const fs::path path = Write_Config("duplicates", "<evaluators>a,b,a</evaluators>");
  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(loaded.ok);
  if (loaded.config.tasks.empty()) return;
  CHECK(Test_IdsEqual(postprover::Collect_EvaluatorIds(loaded.config.tasks[0].evaluators),
                      {"a", "b"}));
}

TEST(Config_EvaluatorsStrategySelector) {
  const fs::path path = Write_Config(
      "strategy",
      "<evaluators strategy=\"selector\"><evaluator ref=\"a\"/><evaluator ref=\"b\"/></evaluators>");
  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(loaded.ok);
  if (loaded.config.tasks.empty()) return;
  const postprover::EvaluatorNode& root = loaded.config.tasks[0].evaluators;
  CHECK(root.type == postprover::EvaluatorNodeType::Selector);
  CHECK_EQ(root.children.size(), static_cast<std::size_t>(2));
}

TEST(Config_UnknownBehaviourNodeIsRejected) {
  const fs::path path = Write_Config(
      "unknown", "<evaluators><fallback><evaluator ref=\"a\"/></fallback></evaluators>");
  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(!loaded.ok);
  bool found = false;
  for (const auto& error : loaded.errors) {
    if (error.find("unknown evaluator behaviour node") != std::string::npos) found = true;
  }
  CHECK(found);
}

TEST(Config_EvaluatorWithoutRefIsRejected) {
  const fs::path path = Write_Config("no_ref", "<evaluators><evaluator/></evaluators>");
  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(!loaded.ok);
  bool found = false;
  for (const auto& error : loaded.errors) {
    if (error.find("without a ref") != std::string::npos) found = true;
  }
  CHECK(found);
}

TEST(Config_TaskLanguagesAreParsed) {
  const fs::path directory = Make_ConfigDirectory("languages");
  const fs::path path = directory / "postprover.xml";
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<postprover version=\"1\">\n"
            "  <plugins>\n"
            "    <plugin id=\"lean\" type=\"parser\" library=\"lean_parser\"/>\n"
            "    <plugin id=\"a\" type=\"evaluator\" library=\"a_evaluator\"/>\n"
            "  </plugins>\n"
            "  <task id=\"multi\" parser=\"lean\" langs=\"zh-CN, en-US\" output=\"out.json\">\n"
            "    <input path=\"sample.lean\"/>\n"
            "    <evaluators><evaluator ref=\"a\"/></evaluators>\n"
            "  </task>\n"
            "  <task id=\"single\" parser=\"lean\" lang=\"en-US\" output=\"out.json\">\n"
            "    <input path=\"sample.lean\"/>\n"
            "    <evaluators><evaluator ref=\"a\"/></evaluators>\n"
            "  </task>\n"
            "</postprover>\n";
  stream.close();

  const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
  CHECK(loaded.ok);
  CHECK_EQ(loaded.config.tasks.size(), static_cast<std::size_t>(2));
  if (loaded.config.tasks.size() != 2) return;
  CHECK_EQ(loaded.config.tasks[0].languages.size(), static_cast<std::size_t>(2));
  if (loaded.config.tasks[0].languages.size() == 2) {
    CHECK_EQ(loaded.config.tasks[0].languages[0], std::string("zh-CN"));
    CHECK_EQ(loaded.config.tasks[0].languages[1], std::string("en-US"));
  }
  CHECK_EQ(loaded.config.tasks[1].languages.size(), static_cast<std::size_t>(1));
  if (!loaded.config.tasks[1].languages.empty()) {
    CHECK_EQ(loaded.config.tasks[1].languages[0], std::string("en-US"));
  }
}

TEST(BehaviourTree_SequenceShortCircuits) {
  postprover::EvaluatorNode root;
  root.type = postprover::EvaluatorNodeType::Sequence;
  root.children.push_back(Leaf("a"));
  root.children.push_back(Leaf("b"));

  std::vector<std::string> order;
  const bool ok = postprover::Invoke_EvaluatorTree(root, [&](const std::string& id) {
    order.push_back(id);
    return id != "a";
  });
  CHECK(!ok);
  CHECK_EQ(order.size(), static_cast<std::size_t>(1));
  if (!order.empty()) CHECK_EQ(order[0], std::string("a"));
}

TEST(BehaviourTree_SelectorStopsAtFirstSuccess) {
  postprover::EvaluatorNode root;
  root.type = postprover::EvaluatorNodeType::Selector;
  root.children.push_back(Leaf("a"));
  root.children.push_back(Leaf("b"));

  std::vector<std::string> order;
  const bool ok = postprover::Invoke_EvaluatorTree(root, [&](const std::string& id) {
    order.push_back(id);
    return id == "b";
  });
  CHECK(ok);
  CHECK_EQ(order.size(), static_cast<std::size_t>(2));
  if (order.size() == 2) {
    CHECK_EQ(order[0], std::string("a"));
    CHECK_EQ(order[1], std::string("b"));
  }
}

TEST(BehaviourTree_ParallelPolicies) {  postprover::EvaluatorNode root;
  root.type = postprover::EvaluatorNodeType::Parallel;
  root.children.push_back(Leaf("a"));
  root.children.push_back(Leaf("b"));

  std::vector<std::string> order;
  auto invoke = [&](bool aOk, bool bOk) {
    order.clear();
    return postprover::Invoke_EvaluatorTree(root, [&](const std::string& id) {
      order.push_back(id);
      return id == "a" ? aOk : bOk;
    });
  };

  CHECK(!invoke(true, false));
  CHECK_EQ(order.size(), static_cast<std::size_t>(2));

  root.requireAll = false;
  CHECK(invoke(true, false));
  CHECK_EQ(order.size(), static_cast<std::size_t>(2));
  CHECK(!invoke(false, false));
}

TEST(Config_ReportFormats) {
  {
    const fs::path path = Write_Config("fmt_html", "<evaluators>a</evaluators>", "html");
    const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
    CHECK(loaded.ok);
    if (!loaded.config.tasks.empty()) {
      CHECK_EQ(loaded.config.tasks[0].format, std::string("html"));
    }
  }
  {
    const fs::path path = Write_Config("fmt_md", "<evaluators>a</evaluators>", "md");
    const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
    CHECK(loaded.ok);
    if (!loaded.config.tasks.empty()) {
      CHECK_EQ(loaded.config.tasks[0].format, std::string("markdown"));
    }
  }
  {
    const fs::path path = Write_Config("fmt_json", "<evaluators>a</evaluators>", "json");
    const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
    CHECK(loaded.ok);
    if (!loaded.config.tasks.empty()) {
      CHECK_EQ(loaded.config.tasks[0].format, std::string("json"));
    }
  }
  {
    const fs::path path = Write_Config("fmt_bad", "<evaluators>a</evaluators>", "pdf");
    const postprover::ConfigLoadResult loaded = postprover::Import_Config(path.u8string());
    CHECK(!loaded.ok);
    bool found = false;
    for (const auto& error : loaded.errors) {
      if (error.find("unsupported output format") != std::string::npos) found = true;
    }
    CHECK(found);
  }
}
