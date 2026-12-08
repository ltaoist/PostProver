#pragma once

// Durable parse store for one task run.
//
// Layout of a parse store directory:
//   packs/            PPB object packs (see ppb.h)
//   parsing.log       append-only commit log, one entry per source file
//   manifest.bin      frozen snapshot written after the parse phase
//
// A source file only becomes visible to evaluators once its commit entry is
// in parsing.log.  Crash recovery truncates every pack back to the highest
// committed offset and drops uncommitted packs.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "postprover/api.h"
#include "postprover/ppb.h"

namespace postprover {

enum class ParseStatus : std::uint32_t { Ok = 0, Failed = 1, Skipped = 2 };

struct ParseRecord {
  std::string path;
  std::uint64_t fingerprint = 0;
  ObjectId root;
  std::uint64_t tokenCount = 0;
  std::uint32_t errorCount = 0;
  std::uint32_t warningCount = 0;
  ParseStatus status = ParseStatus::Ok;
  std::vector<PackExtent> extents;
};

// Stable content fingerprint (FNV-1a 64) used to detect changed sources.
std::uint64_t Compute_Fingerprint(const std::string& text);

class ParseLog {
 public:
  // Opens (or creates) the commit log and replays every valid entry.  A
  // truncated tail left behind by a crash is dropped.  Read-only logs are
  // replayed without modification.
  static std::unique_ptr<ParseLog> Open_Log(const std::filesystem::path& path, bool readOnly,
                                            std::string& error);

  bool Append_Record(const ParseRecord& record, std::string& error);
  bool Flush_Log(std::string& error);

  const std::vector<ParseRecord>& Get_RecordList() const { return records_; }

 private:
  ParseLog() = default;

  std::filesystem::path path_;
  std::ofstream stream_;
  std::vector<ParseRecord> records_;
};

class ParseStore {
 public:
  struct Options {
    std::filesystem::path directory;
    std::uint64_t packSize = 256ull * 1024ull * 1024ull;
  };

  static std::unique_ptr<ParseStore> Create_Store(const Options& options, std::string& error);
  static std::unique_ptr<ParseStore> Open_Store(const Options& options, std::string& error);

  // Serializes `ast` (post-order, once) and appends the commit entry.  The
  // returned id is invalid for failed parses without a tree.
  ObjectId Commit_File(const std::string& path, std::uint64_t fingerprint, const AstNode& ast,
                       std::uint64_t tokenCount, ParseStatus status, std::string& error,
                       std::uint32_t errorCount = 0, std::uint32_t warningCount = 0);

  // Writes manifest.bin, seals the log and makes the packs immutable.
  bool Seal_And_Freeze(std::string& error);
  bool Test_Frozen() const { return frozen_; }

  PPBStore& Get_ObjectStore() { return *objects_; }
  ParseLog& Get_Log() { return *log_; }

  static bool Write_Manifest(const std::filesystem::path& path,
                             const std::vector<ParseRecord>& records, std::string& error);
  static bool Read_Manifest(const std::filesystem::path& path,
                            std::vector<ParseRecord>& records, std::string& error);

  // Truncates packs to their committed extents and removes uncommitted packs.
  // A frozen store (manifest present) needs no recovery.
  static bool Recover_Store(const std::filesystem::path& directory, std::string& error);

  static std::filesystem::path Get_PackDirectory(const std::filesystem::path& directory) {
    return directory / "packs";
  }
  static std::filesystem::path Get_LogPath(const std::filesystem::path& directory) {
    return directory / "parsing.log";
  }
  static std::filesystem::path Get_ManifestPath(const std::filesystem::path& directory) {
    return directory / "manifest.bin";
  }

 private:
  ParseStore() = default;

  std::filesystem::path directory_;
  std::unique_ptr<PPBStore> objects_;
  std::unique_ptr<ParseLog> log_;
  bool frozen_ = false;
};

}  // namespace postprover
