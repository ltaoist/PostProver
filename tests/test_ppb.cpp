#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/worker_pool.h"
#include "postprover/ast_codec.h"
#include "postprover/ast_view.h"
#include "postprover/ppb.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

fs::path Make_TestDirectory(const std::string& name) {
  const fs::path directory = fs::temp_directory_path() / ("postprover_ppb_" + name);
  std::error_code ec;
  fs::remove_all(directory, ec);
  fs::create_directories(directory, ec);
  return directory;
}

bool Test_TreeEqual(const postprover::AstNode& left, const postprover::AstNode& right) {
  if (left.kind != right.kind || left.role != right.role || left.text != right.text) return false;
  if (left.span.begin.offset != right.span.begin.offset) return false;
  if (left.span.begin.line != right.span.begin.line) return false;
  if (left.span.begin.column != right.span.begin.column) return false;
  if (left.span.end.offset != right.span.end.offset) return false;
  if (left.span.end.line != right.span.end.line) return false;
  if (left.span.end.column != right.span.end.column) return false;
  if (left.attributes != right.attributes) return false;
  if (left.children.size() != right.children.size()) return false;
  for (std::size_t i = 0; i < left.children.size(); ++i) {
    if (!Test_TreeEqual(left.children[i], right.children[i])) return false;
  }
  return true;
}

postprover::AstNode Build_SampleTree() {
  postprover::AstNode root("module", "root");
  root.span.begin = {0, 1, 1};
  root.span.end = {48, 4, 9};
  root.Set_Attribute("file", "\xE6\xA0\xB7\xE4\xBE\x8B.lean");  // "样例.lean"
  root.Set_Attribute("index", "0");

  root.Add_Child(postprover::AstNode("def", "declaration"));
  postprover::AstNode& definition = root.children.back();
  definition.text = "def foo := 1";
  definition.span.begin = {0, 1, 1};
  definition.span.end = {12, 1, 13};
  definition.Set_Attribute("name", "foo");

  definition.Add_Child(postprover::AstNode("app", "value"));
  postprover::AstNode& expression = definition.children.back();
  expression.Add_Child(postprover::AstNode("ident", "fn"));
  expression.children.back().text = "foo";
  expression.Add_Child(postprover::AstNode("num", "arg"));
  expression.children.back().text = "1";

  definition.Add_Child(postprover::AstNode("eof", "terminator"));
  return root;
}

}  // namespace

TEST(PPB_ObjectIdRoundtrip) {
  const postprover::ObjectId original = postprover::ObjectId::New_ObjectId(7, 4096 + 12);
  const std::string text = original.ConvertTo_String();
  CHECK_EQ(text.size(), static_cast<std::size_t>(22));
  postprover::ObjectId parsed;
  CHECK(postprover::ObjectId::ConvertFrom_String(text, parsed));
  CHECK(parsed == original);
  CHECK(parsed.Test_Valid());

  postprover::ObjectId invalid;
  CHECK(!invalid.Test_Valid());
  CHECK(!postprover::ObjectId::ConvertFrom_String("not base64!", parsed));
}

TEST(PPB_Crc32cKnownValue) {
  const char* text = "123456789";
  CHECK_EQ(postprover::Compute_Crc32c(text, 9), static_cast<std::uint32_t>(0xE3069283u));
  CHECK_EQ(postprover::Compute_Crc32c("", 0), static_cast<std::uint32_t>(0));
}

TEST(PPB_PackRotation) {
  const fs::path directory = Make_TestDirectory("rotation");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  options.packSize = 4096;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;

  std::vector<postprover::ObjectId> ids;
  for (int i = 0; i < 20; ++i) {
    const std::string payload(1000, static_cast<char>('a' + i));
    const postprover::ObjectId id =
        store->Write_Object(postprover::PPBRecordType::Blob, payload.data(), payload.size(), {}, error);
    CHECK(id.Test_Valid());
    ids.push_back(id);
  }
  CHECK(store->Get_PackIds().size() > 1);
  for (std::uint64_t packId : store->Get_PackIds()) {
    const fs::path path = directory / ("p-" + std::string(12 - std::to_string(packId).size(), '0') +
                                       std::to_string(packId) + ".ppb");
    CHECK(fs::file_size(path) <= 4096);
  }
  for (int i = 0; i < 20; ++i) {
    std::string data;
    CHECK(store->Read_Object(ids[static_cast<std::size_t>(i)], data, error));
    CHECK_EQ(data.size(), static_cast<std::size_t>(1000));
    CHECK_EQ(data[0], static_cast<char>('a' + i));
    CHECK_EQ(data[999], static_cast<char>('a' + i));
  }
}

TEST(PPB_ChunkedObject) {
  const fs::path directory = Make_TestDirectory("chunked");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  options.packSize = 4096;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;

  const std::string smallA = "first";
  const std::string smallB = "second";
  const postprover::ObjectId refA = store->Write_Object(
      postprover::PPBRecordType::Blob, smallA.data(), smallA.size(), {}, error);
  const postprover::ObjectId refB = store->Write_Object(
      postprover::PPBRecordType::Blob, smallB.data(), smallB.size(), {}, error);
  CHECK(refA.Test_Valid());
  CHECK(refB.Test_Valid());

  std::string payload(50000, '\0');
  for (std::size_t i = 0; i < payload.size(); ++i) {
    payload[i] = static_cast<char>((i * 31 + 7) & 0xFF);
  }
  const postprover::ObjectId id = store->Write_Object(
      postprover::PPBRecordType::Blob, payload.data(), payload.size(), {refA, refB}, error);
  CHECK(id.Test_Valid());
  CHECK(store->Get_PackIds().size() > 2);
  for (std::uint64_t packId : store->Get_PackIds()) {
    const fs::path path = directory / ("p-" + std::string(12 - std::to_string(packId).size(), '0') +
                                       std::to_string(packId) + ".ppb");
    CHECK(fs::file_size(path) <= 4096);
  }

  std::string data;
  std::vector<postprover::ObjectId> refs;
  CHECK(store->Read_Object(id, data, refs, error));
  CHECK_EQ(data.size(), payload.size());
  CHECK(data == payload);
  CHECK_EQ(refs.size(), static_cast<std::size_t>(2));
  if (refs.size() == 2) {
    CHECK(refs[0] == refA);
    CHECK(refs[1] == refB);
  }
}

TEST(PPB_AstRoundtrip) {
  const fs::path directory = Make_TestDirectory("ast");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;

  const postprover::AstNode original = Build_SampleTree();
  const postprover::ObjectId root =
      postprover::AstCodec::Write_Tree(original, *store, error);
  CHECK(root.Test_Valid());
  const postprover::AstNode loaded = postprover::AstCodec::Read_Tree(*store, root, error);
  CHECK(Test_TreeEqual(original, loaded));
  CHECK(loaded.Get_Attribute("file") != nullptr);
  if (loaded.Get_Attribute("file") != nullptr) {
    CHECK_EQ(*loaded.Get_Attribute("file"), std::string("\xE6\xA0\xB7\xE4\xBE\x8B.lean"));
  }
  CHECK_EQ(loaded.children.size(), static_cast<std::size_t>(1));
}

TEST(PPB_AstEncodingIsDeterministic) {
  const fs::path firstDirectory = Make_TestDirectory("determinism_a");
  const fs::path secondDirectory = Make_TestDirectory("determinism_b");
  std::string error;
  postprover::PPBStoreOptions firstOptions;
  firstOptions.directory = firstDirectory;
  postprover::PPBStoreOptions secondOptions;
  secondOptions.directory = secondDirectory;
  auto first = postprover::PPBStore::Create_Store(firstOptions, error);
  auto second = postprover::PPBStore::Create_Store(secondOptions, error);
  CHECK(first != nullptr);
  CHECK(second != nullptr);
  if (!first || !second) return;

  const postprover::AstNode tree = Build_SampleTree();
  const postprover::ObjectId firstRoot = postprover::AstCodec::Write_Tree(tree, *first, error);
  const postprover::ObjectId secondRoot = postprover::AstCodec::Write_Tree(tree, *second, error);
  CHECK(firstRoot.Test_Valid());
  CHECK(firstRoot == secondRoot);
  CHECK_EQ(firstRoot.ConvertTo_String(), secondRoot.ConvertTo_String());
}

TEST(PPB_DetectsCorruption) {
  const fs::path directory = Make_TestDirectory("corruption");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;

  const std::string payload = "hello world";
  const postprover::ObjectId id = store->Write_Object(
      postprover::PPBRecordType::Blob, payload.data(), payload.size(), {}, error);
  CHECK(id.Test_Valid());
  CHECK(store->Seal_Store(error));

  const fs::path packPath = directory / "p-000000000001.ppb";
  CHECK(fs::exists(packPath));
  {
    std::fstream file(packPath, std::ios::binary | std::ios::in | std::ios::out);
    CHECK(file.is_open());
    const std::uint64_t payloadOffset = postprover::PPBPack::kHeaderSize +
                                        postprover::PPBPack::kRecordHeaderSize + 2;
    file.seekg(static_cast<std::streamoff>(payloadOffset));
    char byte = 0;
    file.read(&byte, 1);
    byte = static_cast<char>(byte ^ 0x5A);
    file.seekp(static_cast<std::streamoff>(payloadOffset));
    file.write(&byte, 1);
  }

  std::string data;
  CHECK(!store->Read_Object(id, data, error));
  CHECK(!error.empty());
}

TEST(PPB_StoreSealRejectsWrites) {
  const fs::path directory = Make_TestDirectory("sealed");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;
  CHECK(store->Seal_Store(error));
  const std::string payload = "x";
  const postprover::ObjectId id = store->Write_Object(
      postprover::PPBRecordType::Blob, payload.data(), payload.size(), {}, error);
  CHECK(!id.Test_Valid());
  CHECK(!error.empty());
}

TEST(PPB_PackIdAllocatorIsMonotonic) {
  postprover::PackIdAllocator allocator(5);
  CHECK_EQ(allocator.Allocate_PackId(), static_cast<std::uint64_t>(5));
  CHECK_EQ(allocator.Allocate_PackId(), static_cast<std::uint64_t>(6));
  allocator.Advance_To(20);
  CHECK_EQ(allocator.Allocate_PackId(), static_cast<std::uint64_t>(20));
  allocator.Advance_To(3);
  CHECK_EQ(allocator.Peek_NextPackId(), static_cast<std::uint64_t>(21));
}

TEST(PPB_PreparedTreeProducesSameIds) {
  const fs::path firstDirectory = Make_TestDirectory("prepared_a");
  const fs::path secondDirectory = Make_TestDirectory("prepared_b");
  std::string error;
  postprover::PPBStoreOptions firstOptions;
  firstOptions.directory = firstDirectory;
  postprover::PPBStoreOptions secondOptions;
  secondOptions.directory = secondDirectory;
  auto first = postprover::PPBStore::Create_Store(firstOptions, error);
  auto second = postprover::PPBStore::Create_Store(secondOptions, error);
  CHECK(first != nullptr);
  CHECK(second != nullptr);
  if (!first || !second) return;

  const postprover::AstNode tree = Build_SampleTree();
  postprover::PreparedTree prepared;
  CHECK(postprover::AstCodec::Prepare_Tree(tree, prepared, error));
  CHECK(!prepared.Test_Empty());
  const postprover::ObjectId firstRoot =
      postprover::AstCodec::Commit_Tree(prepared, *first, error);
  const postprover::ObjectId secondRoot =
      postprover::AstCodec::Commit_Tree(prepared, *second, error);
  CHECK(firstRoot.Test_Valid());
  CHECK(firstRoot == secondRoot);
  const postprover::AstNode loaded = postprover::AstCodec::Read_Tree(*first, firstRoot, error);
  CHECK(Test_TreeEqual(tree, loaded));
}

TEST(PPB_WorkerPoolRunsEveryIndexOnce) {  postprover::WorkerPool pool(4);
  const std::size_t count = 200;
  std::vector<std::atomic<int>> hits(count);
  std::atomic<int> slotOverflow{0};
  pool.Invoke_Range(count, [&](std::size_t index, std::size_t slot) {
    if (slot >= 4) slotOverflow.fetch_add(1);
    hits[index].fetch_add(1);
  });
  CHECK_EQ(slotOverflow.load(), 0);
  for (const auto& hit : hits) CHECK_EQ(hit.load(), 1);
}

TEST(PPB_AstNodeViewReadsLazily) {
  const fs::path directory = Make_TestDirectory("ast_view");
  std::string error;
  postprover::PPBStoreOptions options;
  options.directory = directory;
  auto store = postprover::PPBStore::Create_Store(options, error);
  CHECK(store != nullptr);
  if (!store) return;

  const postprover::AstNode tree = Build_SampleTree();
  const postprover::ObjectId rootId = postprover::AstCodec::Write_Tree(tree, *store, error);
  CHECK(rootId.Test_Valid());

  postprover::AstNodeView root(store.get(), rootId);
  CHECK(root.Test_Valid());
  CHECK(root.Test_Readable());
  CHECK_EQ(root.Get_Kind(), std::string("module"));
  CHECK_EQ(root.Get_ChildCount(), static_cast<std::size_t>(1));
  CHECK_EQ(root.Get_Attribute("file"), std::string("\xE6\xA0\xB7\xE4\xBE\x8B.lean"));
  CHECK(root.Test_HasAttribute("index"));
  CHECK_EQ(root.Get_Attribute("missing", "fallback"), std::string("fallback"));

  const postprover::AstNodeView definition = root.Get_Child(0);
  CHECK(definition.Test_Valid());
  CHECK_EQ(definition.Get_Kind(), std::string("def"));
  CHECK_EQ(definition.Get_Role(), std::string("declaration"));
  CHECK_EQ(definition.Get_Text(), std::string("def foo := 1"));
  CHECK_EQ(definition.Get_ChildCount(), static_cast<std::size_t>(2));
  CHECK_EQ(definition.Get_Span().end.column, static_cast<std::uint32_t>(13));

  CHECK(!root.Get_Child(7).Test_Valid());
  postprover::AstNodeView missing(store.get(), postprover::ObjectId::New_ObjectId(99, 0));
  CHECK(missing.Test_Valid());
  CHECK(!missing.Test_Readable());
  CHECK(!missing.Get_LoadError().empty());
}
