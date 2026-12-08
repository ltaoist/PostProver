#pragma once

// Durable, append-only storage for a ReportTree.
//
// Layout of a report store directory:
//   packs/        PPB packs holding ReportNode records
//   report.log    append-only commit journal; one entry per evaluator commit
//   manifest.bin  frozen snapshot written when the task finishes
//
// Every commit rewrites only the changed path to the root (copy-on-write in
// PPB terms) and then appends {root, evaluatorId, attempt, pack extents}.  A
// crash truncates packs back to the last committed entry.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "postprover/ppb.h"
#include "postprover/report_tree.h"

namespace postprover {

struct ReportLogEntry {
  ObjectId root;
  std::string evaluatorId;
  std::uint32_t attempt = 1;
  std::vector<PackExtent> extents;
};

class ReportStore {
 public:
  struct Options {
    std::filesystem::path directory;
    std::uint64_t packSize = 256ull * 1024ull * 1024ull;
  };

  static std::unique_ptr<ReportStore> Create_Store(const Options& options, std::string& error);
  static std::unique_ptr<ReportStore> Open_Store(const Options& options, std::string& error);

  // Persists every node whose serialized form changed since the last commit.
  bool Commit_Tree(const ReportTree& tree, const std::string& evaluatorId,
                   std::uint32_t attempt, std::string& error);

  // Writes manifest.bin and stops accepting commits.
  bool Seal(std::string& error);

  bool Test_Committed(const std::string& evaluatorId) const;
  const std::vector<ReportLogEntry>& Get_Entries() const { return entries_; }
  ReportTree& Get_Tree() { return tree_; }
  const ReportTree& Get_Tree() const { return tree_; }
  ObjectId Get_RootObject() const { return rootObject_; }
  bool Test_Sealed() const { return sealed_; }

  static std::filesystem::path Get_LogPath(const std::filesystem::path& directory) {
    return directory / "report.log";
  }
  static std::filesystem::path Get_ManifestPath(const std::filesystem::path& directory) {
    return directory / "manifest.bin";
  }
  static std::filesystem::path Get_PackDirectory(const std::filesystem::path& directory) {
    return directory / "packs";
  }

 private:
  ReportStore() = default;

  bool Load_Root(std::string& error);
  bool Append_Entry(const ReportLogEntry& entry, std::string& error);
  bool Write_Manifest(std::string& error);

  Options options_;
  std::unique_ptr<PPBStore> objects_;
  std::ofstream log_;
  std::vector<ReportLogEntry> entries_;
  std::map<ReportNodeId, ObjectId> ids_;
  std::map<ReportNodeId, std::string> signatures_;
  ReportTree tree_;
  ObjectId rootObject_;
  bool sealed_ = false;
};

}  // namespace postprover
