#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "postprover/checkpoint.h"
#include "postprover/parse_store.h"
#include "postprover/run_state.h"
#include "postprover/runtime.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

fs::path Make_TestDirectory(const std::string& name) {
  const fs::path directory = fs::temp_directory_path() / ("postprover_state_" + name);
  std::error_code ec;
  fs::remove_all(directory, ec);
  fs::create_directories(directory, ec);
  return directory;
}

void Add_EvaluatorLeaf(postprover::TaskConfig& task, const std::string& ref) {
  postprover::EvaluatorNode leaf;
  leaf.type = postprover::EvaluatorNodeType::Evaluator;
  leaf.ref = ref;
  task.evaluators.children.push_back(std::move(leaf));
}

postprover::Config Build_Config() {
  postprover::Config config;
  config.directory = POSTPROVER_SOURCE_DIR;
  postprover::PluginConfig parser;
  parser.id = "lean";
  parser.kind = "parser";
  parser.library = "lean_parser";
  config.plugins.push_back(parser);
  postprover::PluginConfig evaluator;
  evaluator.id = "file_overview";
  evaluator.kind = "evaluator";
  evaluator.library = "file_overview_evaluator";
  config.plugins.push_back(evaluator);
  evaluator.id = "namespaces";
  evaluator.library = "namespaces_evaluator";
  config.plugins.push_back(evaluator);
  evaluator.id = "proof_chain";
  evaluator.library = "proof_chain_evaluator";
  config.plugins.push_back(evaluator);

  postprover::TaskConfig task;
  task.id = "resume";
  task.parser = "lean";
  Add_EvaluatorLeaf(task, "file_overview");
  postprover::InputSpec input;
  input.path = "math/primes-5000-5020/Solution.lean";
  task.inputs.push_back(input);
  config.tasks.push_back(task);
  return config;
}

postprover::Config Build_DirectoryConfig() {
  postprover::Config config = Build_Config();
  config.tasks.clear();
  postprover::TaskConfig task;
  task.id = "parallel";
  task.parser = "lean";
  Add_EvaluatorLeaf(task, "file_overview");
  postprover::InputSpec input;
  input.path = "math/primes-5000-5020";
  input.recursive = true;
  task.inputs.push_back(input);
  config.tasks.push_back(task);
  return config;
}

std::vector<postprover::ParseRecord> Read_ManifestRecords(const fs::path& workspace) {  std::vector<postprover::ParseRecord> records;
  std::string error;
  postprover::ParseStore::Read_Manifest(
      postprover::ParseStore::Get_ManifestPath(workspace / "parse"), records, error);
  return records;
}

std::string Read_TextFile(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

}  // namespace

TEST(Checkpoint_SaveLoadAndFallback) {
  const fs::path directory = Make_TestDirectory("checkpoint");
  std::string error;
  auto checkpoint = postprover::CheckpointControl::Open(directory, error);
  CHECK(checkpoint != nullptr);
  if (!checkpoint) return;
  CHECK(!checkpoint->Test_Resumed());

  postprover::CheckpointState first;
  first.stateRoot = postprover::ObjectId::New_ObjectId(1, 64);
  first.cursor = 7;
  first.metadata = "batch-1";
  CHECK(checkpoint->Save_Checkpoint(first, error));

  auto reopened = postprover::CheckpointControl::Open(directory, error);
  CHECK(reopened != nullptr);
  if (!reopened) return;
  CHECK(reopened->Test_Resumed());
  CHECK(reopened->Get_State().stateRoot == first.stateRoot);
  CHECK_EQ(reopened->Get_State().cursor, static_cast<std::uint64_t>(7));
  CHECK_EQ(reopened->Get_State().metadata, std::string("batch-1"));

  postprover::CheckpointState second;
  second.stateRoot = postprover::ObjectId::New_ObjectId(1, 96);
  second.cursor = 9;
  second.metadata = "batch-2";
  CHECK(reopened->Save_Checkpoint(second, error));
  CHECK(fs::exists(reopened->Get_PreviousPath()));

  {
    std::ofstream stream(reopened->Get_CheckpointPath(), std::ios::binary | std::ios::trunc);
    stream.write("broken", 6);
  }
  auto fallback = postprover::CheckpointControl::Open(directory, error);
  CHECK(fallback != nullptr);
  if (!fallback) return;
  CHECK(fallback->Test_Resumed());
  CHECK_EQ(fallback->Get_State().cursor, static_cast<std::uint64_t>(7));
  CHECK_EQ(fallback->Get_State().metadata, std::string("batch-1"));
}

TEST(Checkpoint_StateStoreRoundtrip) {
  const fs::path directory = Make_TestDirectory("state_store");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;

  postprover::StateWriter writer(*store);
  const postprover::ObjectId leaf = writer.Write_Text("leaf state", error);
  CHECK(leaf.Test_Valid());
  const postprover::ObjectId root =
      writer.Write_Record("root", 4, {leaf}, error);
  CHECK(root.Test_Valid());

  postprover::StateReader reader(*store);
  std::string rootData;
  std::vector<postprover::ObjectId> refs;
  CHECK(reader.Read_Record(root, rootData, refs, error));
  CHECK_EQ(rootData, std::string("root"));
  CHECK_EQ(refs.size(), static_cast<std::size_t>(1));
  if (refs.size() == 1) {
    std::string leafData;
    CHECK(reader.Read_Text(refs[0], leafData, error));
    CHECK_EQ(leafData, std::string("leaf state"));
  }
}

TEST(RunState_Roundtrip) {
  const fs::path directory = Make_TestDirectory("run_state");
  std::string error;
  postprover::RunStateData state;
  state.runId = "run-42";
  state.taskId = "resume";
  state.attempt = 3;
  state.status = "running";
  CHECK(postprover::RunState::Write_RunState(directory, state, error));

  postprover::RunStateData loaded;
  CHECK(postprover::RunState::Read_RunState(directory, loaded, error));
  CHECK_EQ(loaded.runId, std::string("run-42"));
  CHECK_EQ(loaded.taskId, std::string("resume"));
  CHECK_EQ(loaded.attempt, static_cast<std::uint32_t>(3));
  CHECK_EQ(loaded.status, std::string("running"));

  const fs::path path = directory / "run.state";
  {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << "PPRS 1 3 running\nrun-42\nresume\n12345\n";
  }
  CHECK(!postprover::RunState::Read_RunState(directory, loaded, error));
}

TEST(PPBStore_RecoverPacksDropsTornTail) {
  const fs::path directory = Make_TestDirectory("recover_packs");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;
  const postprover::ObjectId id =
      store->Write_Object(postprover::PPBRecordType::Blob, "state", 5, {}, error);
  CHECK(id.Test_Valid());
  store.reset();

  const fs::path packPath = directory / "p-000000000001.ppb";
  const std::uintmax_t validSize = fs::file_size(packPath);
  {
    std::ofstream tail(packPath, std::ios::binary | std::ios::app);
    tail.write("torn-record", 11);
  }
  CHECK_EQ(fs::file_size(packPath), validSize + 11);

  CHECK(postprover::PPBStore::Recover_Packs(directory, error));
  CHECK_EQ(fs::file_size(packPath), validSize);

  auto reopened = postprover::PPBStore::Create_Store(options, error);
  CHECK(reopened != nullptr);
  if (!reopened) return;
  std::string data;
  CHECK(reopened->Read_Object(id, data, error));
  CHECK_EQ(data, std::string("state"));
}

TEST(Runtime_ResumeKeepsRunIdAndIncrementsAttempt) {
  const fs::path directory = Make_TestDirectory("runtime_resume");
  const postprover::Config config = Build_Config();

  postprover::RunOptions options;
  options.pluginDirectories.push_back(POSTPROVER_SOURCE_DIR "/build/bin/Release");
  options.tmpDirectory = (directory / "tmp").u8string();
  options.runId = "resume-run";
  options.outputDirectory = (directory / "out").u8string();
  options.packSize = 1ull << 20;
  options.workers = 1;
  options.quiet = true;

  postprover::RunSummary first = postprover::Invoke_Config(config, options);
  CHECK(first.ok);
  CHECK_EQ(first.tasks.size(), static_cast<std::size_t>(1));

  const fs::path workspace = directory / "tmp" / "resume-run-resume";
  CHECK(fs::exists(workspace / "run.state"));
  CHECK(fs::exists(workspace / "parse" / "manifest.bin"));
  const std::uintmax_t logSize = fs::file_size(workspace / "parse" / "parsing.log");

  postprover::RunStateData state;
  std::string error;
  CHECK(postprover::RunState::Read_RunState(workspace, state, error));
  CHECK_EQ(state.attempt, static_cast<std::uint32_t>(1));
  CHECK_EQ(state.status, std::string("complete"));

  options.resume = true;
  postprover::RunSummary second = postprover::Invoke_Config(config, options);
  CHECK(second.ok);
  CHECK_EQ(fs::file_size(workspace / "parse" / "parsing.log"), logSize);
  CHECK(postprover::RunState::Read_RunState(workspace, state, error));
  CHECK_EQ(state.attempt, static_cast<std::uint32_t>(2));
  CHECK_EQ(state.status, std::string("complete"));
}

TEST(Runtime_ResumeFindsLatestUnfinishedRun) {
  const fs::path directory = Make_TestDirectory("runtime_auto_resume");
  const postprover::Config config = Build_Config();

  postprover::RunOptions options;
  options.pluginDirectories.push_back(POSTPROVER_SOURCE_DIR "/build/bin/Release");
  options.tmpDirectory = (directory / "tmp").u8string();
  options.outputDirectory = (directory / "out").u8string();
  options.packSize = 1ull << 20;
  options.workers = 1;
  options.quiet = true;

  postprover::RunSummary first = postprover::Invoke_Config(config, options);
  CHECK(first.ok);

  fs::path workspace;
  std::size_t workspaceCount = 0;
  for (fs::directory_iterator iterator(directory / "tmp"), end; iterator != end; ++iterator) {
    if (!iterator->is_directory()) continue;
    if (!fs::exists(iterator->path() / "run.state")) continue;
    workspace = iterator->path();
    ++workspaceCount;
  }
  CHECK_EQ(workspaceCount, std::size_t{1});
  CHECK(!workspace.empty());

  const std::uintmax_t logSize = fs::file_size(workspace / "parse" / "parsing.log");
  options.resume = true;
  postprover::RunSummary second = postprover::Invoke_Config(config, options);
  CHECK(second.ok);
  CHECK_EQ(fs::file_size(workspace / "parse" / "parsing.log"), logSize);

  postprover::RunStateData state;
  std::string error;
  CHECK(postprover::RunState::Read_RunState(workspace, state, error));
  CHECK_EQ(state.attempt, static_cast<std::uint32_t>(2));
  CHECK_EQ(state.status, std::string("complete"));

  workspaceCount = 0;
  for (fs::directory_iterator iterator(directory / "tmp"), end; iterator != end; ++iterator) {
    if (iterator->is_directory() && fs::exists(iterator->path() / "run.state")) ++workspaceCount;
  }
  CHECK_EQ(workspaceCount, std::size_t{1});
}

TEST(Runtime_BehaviourTreeSelectorSkipsLaterEvaluators) {
  const fs::path directory = Make_TestDirectory("bt_selector");
  postprover::Config config = Build_Config();
  postprover::TaskConfig& task = config.tasks[0];
  task.id = "bt";
  task.evaluators = postprover::EvaluatorNode();
  postprover::EvaluatorNode selector;
  selector.type = postprover::EvaluatorNodeType::Selector;
  postprover::EvaluatorNode first;
  first.type = postprover::EvaluatorNodeType::Evaluator;
  first.ref = "file_overview";
  postprover::EvaluatorNode second;
  second.type = postprover::EvaluatorNodeType::Evaluator;
  second.ref = "namespaces";
  selector.children.push_back(std::move(first));
  selector.children.push_back(std::move(second));
  task.evaluators.children.push_back(std::move(selector));

  postprover::RunOptions options;
  options.tmpDirectory = (directory / "tmp").u8string();
  options.outputDirectory = (directory / "out").u8string();
  options.packSize = 1ull << 20;
  options.workers = 1;
  options.quiet = true;

  postprover::RunSummary summary = postprover::Invoke_Config(config, options);
  CHECK(summary.ok);
  CHECK_EQ(summary.tasks.size(), static_cast<std::size_t>(1));
  if (summary.tasks.empty()) return;
  const std::string& report = summary.tasks[0].text;
  CHECK(report.find("\"name\": \"file_overview\"") != std::string::npos);
  CHECK(report.find("\"name\": \"namespaces\"") == std::string::npos);
}

TEST(Runtime_ParallelParseIsDeterministic) {
  const fs::path directory = Make_TestDirectory("parallel");
  const postprover::Config config = Build_DirectoryConfig();

  auto runWith = [&](const std::string& subdirectory, std::size_t workers) {
    postprover::RunOptions options;
    options.tmpDirectory = (directory / subdirectory).u8string();
    options.outputDirectory = (directory / (subdirectory + "-out")).u8string();
    options.runId = "parallel";
    options.packSize = 1ull << 20;
    options.workers = workers;
    options.quiet = true;
    return postprover::Invoke_Config(config, options);
  };

  postprover::RunSummary single = runWith("single", 1);
  postprover::RunSummary parallel = runWith("parallel", 4);
  CHECK(single.ok);
  CHECK(parallel.ok);

  const std::vector<postprover::ParseRecord> singleRecords =
      Read_ManifestRecords(directory / "single" / "parallel-parallel");
  const std::vector<postprover::ParseRecord> parallelRecords =
      Read_ManifestRecords(directory / "parallel" / "parallel-parallel");
  CHECK_EQ(singleRecords.size(), parallelRecords.size());
  CHECK(!singleRecords.empty());
  CHECK_EQ(singleRecords.size(), parallelRecords.size());
  for (std::size_t index = 0; index < singleRecords.size() && index < parallelRecords.size();
       ++index) {
    CHECK_EQ(singleRecords[index].path, parallelRecords[index].path);
    CHECK(singleRecords[index].root == parallelRecords[index].root);
    CHECK_EQ(singleRecords[index].tokenCount, parallelRecords[index].tokenCount);
  }
}

TEST(Runtime_WritesHtmlAndMarkdownReports) {
  const fs::path directory = Make_TestDirectory("report_formats");
  postprover::Config config = Build_Config();
  postprover::TaskConfig& task = config.tasks[0];

  postprover::RunOptions options;
  options.tmpDirectory = (directory / "tmp").u8string();
  options.outputDirectory = (directory / "out").u8string();
  options.packSize = 1ull << 20;
  options.workers = 1;
  options.quiet = true;

  task.id = "html";
  task.format = "html";
  task.languages = {"en-US"};
  postprover::RunSummary htmlRun = postprover::Invoke_Config(config, options);
  CHECK(htmlRun.ok);
  const fs::path htmlPath = directory / "out" / "html" / "index.html";
  CHECK(fs::exists(htmlPath));
  CHECK(fs::exists(directory / "out" / "html" / "style.css"));
  CHECK(fs::exists(directory / "out" / "html" / "sigma.min.js"));
  CHECK(fs::exists(directory / "out" / "html" / "graphology.umd.min.js"));
  const std::string html = Read_TextFile(htmlPath);
  CHECK(html.find("<!DOCTYPE html>") == 0);
  CHECK(html.find("html") != std::string::npos);
  CHECK(html.find("Contents") != std::string::npos);
  CHECK(html.find("src=\"sigma.min.js\"") != std::string::npos);

  task.id = "md";
  task.format = "markdown";
  postprover::RunSummary markdownRun = postprover::Invoke_Config(config, options);
  CHECK(markdownRun.ok);
  const fs::path markdownPath = directory / "out" / "md.md";
  CHECK(fs::exists(markdownPath));
  const std::string markdown = Read_TextFile(markdownPath);
  CHECK(markdown.rfind("# md", 0) == 0);
  CHECK(markdown.find("## Files") != std::string::npos);
}

TEST(Runtime_RequiresTemporaryDirectory) {
  const postprover::Config config = Build_Config();
  postprover::RunOptions options;
  options.quiet = true;

  postprover::RunSummary summary = postprover::Invoke_Config(config, options);
  CHECK(!summary.ok);
  CHECK(!summary.errors.empty());
  bool found = false;
  for (const auto& error : summary.errors) {
    if (error.find("temporary directory") != std::string::npos) found = true;
  }
  CHECK(found);
}
