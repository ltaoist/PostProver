#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "postprover/ast_codec.h"
#include "postprover/parse_store.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

fs::path Make_TestDirectory(const std::string& name) {
  const fs::path directory = fs::temp_directory_path() / ("postprover_parse_" + name);
  std::error_code ec;
  fs::remove_all(directory, ec);
  fs::create_directories(directory, ec);
  return directory;
}

postprover::AstNode Build_Tree(const std::string& text) {
  postprover::AstNode root("module", "root");
  root.text = text;
  root.Add_Child(postprover::AstNode("decl", "declaration"));
  root.children.back().text = "declaration";
  return root;
}

postprover::ParseStore::Options Make_Options(const fs::path& directory, std::uint64_t packSize) {
  postprover::ParseStore::Options options;
  options.directory = directory;
  options.packSize = packSize;
  return options;
}

bool Test_TreeEqual(const postprover::AstNode& left, const postprover::AstNode& right) {
  if (left.kind != right.kind || left.role != right.role || left.text != right.text) return false;
  if (left.children.size() != right.children.size()) return false;
  for (std::size_t i = 0; i < left.children.size(); ++i) {
    if (!Test_TreeEqual(left.children[i], right.children[i])) return false;
  }
  return true;
}

}  // namespace

TEST(ParseStore_CommitAndFreeze) {
  const fs::path directory = Make_TestDirectory("commit");
  std::string error;
  auto store = postprover::ParseStore::Create_Store(Make_Options(directory, 1 << 20), error);
  CHECK(store != nullptr);
  if (!store) return;

  const postprover::AstNode tree = Build_Tree("first source");
  const postprover::ObjectId root =
      store->Commit_File("src/a.lean", 12345, tree, 42, postprover::ParseStatus::Ok, error);
  CHECK(root.Test_Valid());
  CHECK_EQ(store->Get_Log().Get_RecordList().size(), static_cast<std::size_t>(1));
  CHECK(store->Seal_And_Freeze(error));
  CHECK(store->Test_Frozen());
  CHECK(fs::exists(postprover::ParseStore::Get_ManifestPath(directory)));

  std::vector<postprover::ParseRecord> records;
  CHECK(postprover::ParseStore::Read_Manifest(
      postprover::ParseStore::Get_ManifestPath(directory), records, error));
  CHECK_EQ(records.size(), static_cast<std::size_t>(1));
  if (records.size() == 1) {
    CHECK_EQ(records[0].path, std::string("src/a.lean"));
    CHECK_EQ(records[0].fingerprint, static_cast<std::uint64_t>(12345));
    CHECK_EQ(records[0].tokenCount, static_cast<std::uint64_t>(42));
    CHECK(records[0].root == root);
    CHECK(records[0].status == postprover::ParseStatus::Ok);
    CHECK_EQ(records[0].extents.size(), static_cast<std::size_t>(1));
  }

  const postprover::AstNode loaded =
      postprover::AstCodec::Read_Tree(store->Get_ObjectStore(), root, error);
  CHECK(Test_TreeEqual(tree, loaded));
}

TEST(ParseStore_TruncatedLogTailIsDropped) {
  const fs::path directory = Make_TestDirectory("log_tail");
  std::string error;
  {
    auto store = postprover::ParseStore::Create_Store(Make_Options(directory, 1 << 20), error);
    CHECK(store != nullptr);
    if (!store) return;
    CHECK(store->Commit_File("a.lean", 1, Build_Tree("a"), 1, postprover::ParseStatus::Ok, error)
              .Test_Valid());
    CHECK(store->Commit_File("b.lean", 2, Build_Tree("b"), 2, postprover::ParseStatus::Ok, error)
              .Test_Valid());
  }

  const fs::path logPath = postprover::ParseStore::Get_LogPath(directory);
  const std::uintmax_t validSize = fs::file_size(logPath);
  {
    std::ofstream tail(logPath, std::ios::binary | std::ios::app);
    tail.write("PPLC\x01\x00", 6);
  }
  CHECK_EQ(fs::file_size(logPath), validSize + 6);

  auto store = postprover::ParseStore::Create_Store(Make_Options(directory, 1 << 20), error);
  CHECK(store != nullptr);
  if (!store) return;
  CHECK_EQ(store->Get_Log().Get_RecordList().size(), static_cast<std::size_t>(2));
  CHECK_EQ(fs::file_size(logPath), validSize);
  CHECK(store->Commit_File("c.lean", 3, Build_Tree("c"), 3, postprover::ParseStatus::Ok, error)
            .Test_Valid());
  CHECK_EQ(store->Get_Log().Get_RecordList().size(), static_cast<std::size_t>(3));
}

TEST(ParseStore_RecoveryTruncatesUncommittedWrites) {
  const fs::path directory = Make_TestDirectory("recovery");
  std::string error;
  postprover::ObjectId committedRoot;
  std::uint64_t committedEnd = 0;
  {
    auto store = postprover::ParseStore::Create_Store(Make_Options(directory, 4096), error);
    CHECK(store != nullptr);
    if (!store) return;
    const postprover::AstNode tree = Build_Tree("committed");
    committedRoot =
        store->Commit_File("a.lean", 1, tree, 1, postprover::ParseStatus::Ok, error);
    CHECK(committedRoot.Test_Valid());
    const auto& records = store->Get_Log().Get_RecordList();
    CHECK_EQ(records.size(), static_cast<std::size_t>(1));
    if (!records.empty() && !records[0].extents.empty()) {
      committedEnd = records[0].extents[0].endOffset;
    }
    CHECK(committedEnd > 0);

    std::string uncommitted(3700, 'u');
    const postprover::ObjectId extra = store->Get_ObjectStore().Write_Object(
        postprover::PPBRecordType::Blob, uncommitted.data(), uncommitted.size(), {}, error);
    CHECK(extra.Test_Valid());
    std::string overflow(3700, 'o');
    const postprover::ObjectId uncommittedOverflow = store->Get_ObjectStore().Write_Object(
        postprover::PPBRecordType::Blob, overflow.data(), overflow.size(), {}, error);
    CHECK(uncommittedOverflow.Test_Valid());
  }

  const fs::path firstPack = directory / "packs" / "p-000000000001.ppb";
  CHECK(fs::file_size(firstPack) > committedEnd);

  CHECK(postprover::ParseStore::Recover_Store(directory, error));
  CHECK_EQ(fs::file_size(firstPack), static_cast<std::uintmax_t>(committedEnd));
  CHECK(!fs::exists(directory / "packs" / "p-000000000002.ppb"));

  auto reopened = postprover::ParseStore::Create_Store(Make_Options(directory, 4096), error);
  CHECK(reopened != nullptr);
  if (!reopened) return;
  CHECK_EQ(reopened->Get_Log().Get_RecordList().size(), static_cast<std::size_t>(1));
  const postprover::AstNode loaded =
      postprover::AstCodec::Read_Tree(reopened->Get_ObjectStore(), committedRoot, error);
  CHECK(Test_TreeEqual(Build_Tree("committed"), loaded));
}

TEST(ParseStore_RecoveryRemovesOrphanPack) {
  const fs::path directory = Make_TestDirectory("orphan");
  std::string error;
  {
    auto store = postprover::ParseStore::Create_Store(Make_Options(directory, 4096), error);
    CHECK(store != nullptr);
    if (!store) return;
    CHECK(store->Commit_File("a.lean", 1, Build_Tree("a"), 1, postprover::ParseStatus::Ok, error)
              .Test_Valid());
    // Fill the first pack, then write one more uncommitted object into a new pack.
    std::string filler(3000, 'f');
    CHECK(store->Get_ObjectStore().Write_Object(postprover::PPBRecordType::Blob, filler.data(),
                                                filler.size(), {}, error)
              .Test_Valid());
    std::string overflow(3000, 'o');
    CHECK(store->Get_ObjectStore().Write_Object(postprover::PPBRecordType::Blob, overflow.data(),
                                                overflow.size(), {}, error)
              .Test_Valid());
  }
  CHECK(fs::exists(directory / "packs" / "p-000000000002.ppb"));
  CHECK(postprover::ParseStore::Recover_Store(directory, error));
  CHECK(!fs::exists(directory / "packs" / "p-000000000002.ppb"));

  auto store = postprover::ParseStore::Create_Store(Make_Options(directory, 4096), error);
  CHECK(store != nullptr);
  if (!store) return;
  CHECK_EQ(store->Get_ObjectStore().Get_NextPackId(), static_cast<std::uint64_t>(2));
}

TEST(ParseStore_FingerprintIsStable) {
  CHECK_EQ(postprover::Compute_Fingerprint("abc"), postprover::Compute_Fingerprint("abc"));
  CHECK(postprover::Compute_Fingerprint("abc") != postprover::Compute_Fingerprint("abd"));
}
