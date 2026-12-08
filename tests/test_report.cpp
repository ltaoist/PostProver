#include <filesystem>
#include <string>

#include "core/report_store.h"
#include "postprover/report_tree.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

fs::path Make_ReportDirectory(const std::string& name) {
  const fs::path directory = fs::temp_directory_path() / ("postprover_report_" + name);
  std::error_code ec;
  fs::remove_all(directory, ec);
  fs::create_directories(directory, ec);
  return directory;
}

}  // namespace

TEST(ReportTree_TransactionsAndRollback) {
  postprover::ReportTree tree;
  std::string error;
  CHECK_EQ(tree.Get_Name(tree.Get_Root()), std::string("report"));

  CHECK(!tree.Set_Content(tree.Get_Root(), "outside", error));
  CHECK(tree.Begin_Transaction("summary", error));
  CHECK(tree.Set_Content(tree.Get_Root(), "# root", error));
  postprover::ReportNodeId child = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "child", "Child", child, error));
  CHECK(tree.Set_Content(child, "hello", error));

  postprover::ReportNodeId found = postprover::kInvalidReportNode;
  CHECK(tree.Find("child", found));
  CHECK_EQ(tree.Get_Content(found), std::string("hello"));

  tree.Rollback();
  CHECK(!tree.Find("child", found));
  CHECK_EQ(tree.Get_Content(tree.Get_Root()), std::string());

  CHECK(tree.Begin_Transaction("summary", error));
  CHECK(tree.Create_Node(tree.Get_Root(), "child", "Child", child, error));
  CHECK(tree.Set_Content(child, "hello", error));
  CHECK(tree.Commit(error));
  CHECK(tree.Find("child", found));
  CHECK_EQ(tree.Get_Content(found), std::string("hello"));
}

TEST(ReportTree_RejectsDuplicateNames) {
  postprover::ReportTree tree;
  std::string error;
  CHECK(tree.Begin_Transaction("summary", error));
  postprover::ReportNodeId first = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "metrics", "Metrics", first, error));
  postprover::ReportNodeId second = postprover::kInvalidReportNode;
  CHECK(!tree.Create_Node(tree.Get_Root(), "metrics", "Metrics again", second, error));
  CHECK(!error.empty());
  tree.Rollback();
}

TEST(ReportStore_CommitAndReload) {
  const fs::path directory = Make_ReportDirectory("store");
  postprover::ReportStore::Options options;
  options.directory = directory;
  options.packSize = 1u << 20;

  std::string error;
  auto store = postprover::ReportStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (store == nullptr) return;

  postprover::ReportTree& tree = store->Get_Tree();
  CHECK(tree.Begin_Transaction("summary", error));
  CHECK(tree.Set_Content(tree.Get_Root(), "# summary", error));
  postprover::ReportNodeId metrics = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "metrics", "Metrics", metrics, error));
  CHECK(tree.Set_Content(metrics, "| kind | count |\n| --- | --- |\n| def | 3 |", error));
  CHECK(tree.Commit(error));
  CHECK(store->Commit_Tree(tree, "summary", 1, error));
  CHECK(store->Test_Committed("summary"));

  CHECK(tree.Begin_Transaction("declarations", error));
  postprover::ReportNodeId table = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "table", "Declarations", table, error));
  CHECK(tree.Set_Content(table, "| name | kind |", error));
  CHECK(tree.Commit(error));
  CHECK(store->Commit_Tree(tree, "declarations", 1, error));
  CHECK(store->Seal(error));

  auto reopened = postprover::ReportStore::Open_Store(options, error);
  CHECK(reopened != nullptr);
  if (reopened == nullptr) return;
  CHECK(reopened->Test_Committed("summary"));
  CHECK(reopened->Test_Committed("declarations"));
  postprover::ReportNodeId found = postprover::kInvalidReportNode;
  CHECK(reopened->Get_Tree().Find("metrics", found));
  CHECK_EQ(reopened->Get_Tree().Get_Content(found),
           std::string("| kind | count |\n| --- | --- |\n| def | 3 |"));
}

TEST(ReportStore_RollbackDoesNotPersist) {
  const fs::path directory = Make_ReportDirectory("rollback");
  postprover::ReportStore::Options options;
  options.directory = directory;
  options.packSize = 1u << 20;

  std::string error;
  auto store = postprover::ReportStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (store == nullptr) return;

  postprover::ReportTree& tree = store->Get_Tree();
  CHECK(tree.Begin_Transaction("broken", error));
  postprover::ReportNodeId node = postprover::kInvalidReportNode;
  CHECK(tree.Create_Node(tree.Get_Root(), "broken", "Broken", node, error));
  CHECK(tree.Set_Content(node, "partial", error));
  tree.Rollback();
  CHECK(!store->Test_Committed("broken"));

  postprover::ReportNodeId found = postprover::kInvalidReportNode;
  CHECK(!tree.Find("broken", found));
}
