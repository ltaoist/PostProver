#pragma once

// Read-only model for PostProver tmp workspaces.
//
// Everything in this module opens files with std::ifstream.  It never creates
// directories, never takes a run lock, never recovers/truncates logs or packs,
// and never writes a byte back to the workspace.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "postprover/api.h"
#include "postprover/parse_store.h"
#include "postprover/ppb.h"
#include "postprover/run_state.h"

namespace ppb_reader {

using postprover::AstNode;
using postprover::ObjectId;
using postprover::ParseRecord;
using postprover::PPBStore;

// One physical record inside a .ppb pack.
struct RecordEntry {
  std::uint64_t offset = 0;
  std::uint16_t type = 0;
  std::uint16_t flags = 0;
  std::uint64_t payloadSize = 0;
  std::uint32_t refCount = 0;
  std::uint64_t totalSize = 0;
};

struct PackInfo {
  std::filesystem::path path;
  std::uint64_t fileSize = 0;
  bool headerOk = false;
  std::uint16_t version = 0;
  std::uint64_t declaredPackId = 0;
  std::uint64_t maxSize = 0;
  bool sealed = false;
  std::uint64_t trailerRecordCount = 0;
  bool trailerCrcOk = false;
  std::uint64_t astRecords = 0;
  std::uint64_t blobRecords = 0;
  std::uint64_t reportRecords = 0;
  std::uint64_t chunkedHeaders = 0;
  std::uint64_t chunkParts = 0;
  std::vector<RecordEntry> records;
  std::string error;
  std::string trailingError;
};

struct CheckpointInfo {
  bool exists = false;
  bool valid = false;
  std::uint64_t fileSize = 0;
  ObjectId stateRoot;
  std::uint64_t cursor = 0;
  std::string metadata;
  std::string error;
};

struct EvalInfo {
  std::string id;
  bool hasStateDir = false;
  std::uint64_t statePackCount = 0;
  std::uint64_t stateBytes = 0;
  std::uint64_t stateRecordCount = 0;
  CheckpointInfo checkpoint;
};

struct ParseLogInfo {
  bool exists = false;
  std::uint64_t fileSize = 0;
  std::uint64_t validSize = 0;
  std::uint64_t recordCount = 0;
  bool truncated = false;
  std::string error;
};

struct RunSummary {
  std::string name;
  std::filesystem::path workspace;
  bool hasRunState = false;
  postprover::RunStateData runState;
  std::string runStateError;
  bool hasManifest = false;
  std::uint64_t manifestSize = 0;
  bool hasParsingLog = false;
  std::uint64_t logSize = 0;
  std::uint64_t parsePackCount = 0;
  std::uint64_t parsePackBytes = 0;
  std::uint64_t evalCount = 0;
  std::string error;
};

struct RunDetail {
  RunSummary summary;
  std::string runStateRaw;
  std::string configSnapshot;
  bool hasConfigSnapshot = false;
  std::uint64_t configSnapshotSize = 0;

  ParseLogInfo logInfo;
  bool manifestValid = false;
  std::string manifestError;
  std::uint64_t manifestRecordCount = 0;

  std::string recordSource;  // "manifest.bin", "parsing.log" or "none"
  std::vector<ParseRecord> records;

  std::vector<PackInfo> parsePacks;
  std::vector<EvalInfo> evals;

  std::uint64_t fileCount = 0;
  std::uint64_t okCount = 0;
  std::uint64_t failedCount = 0;
  std::uint64_t skippedCount = 0;
  std::uint64_t totalTokens = 0;
  std::uint64_t totalErrors = 0;
  std::uint64_t totalWarnings = 0;
};

// Lists every run workspace directly under `root`.  If `root` itself looks like
// a workspace, it is returned as the single entry.
bool ScanRoot(const std::filesystem::path& root, std::vector<RunSummary>& runs, std::string& error);

// Reads every piece of status available for one workspace.
bool LoadRun(const std::filesystem::path& workspace, RunDetail& detail, std::string& error);

// Raw read helpers (all read-only).
bool ReadFileBytes(const std::filesystem::path& path, std::string& out, std::string& error,
                   std::size_t maxBytes = 16ull * 1024ull * 1024ull);
bool ReadRecordBytes(const PackInfo& pack, const RecordEntry& record, std::string& out,
                     bool& crcOk, std::string& error);

// Opens <workspace>/parse/packs as a read-only PPB store.
std::unique_ptr<PPBStore> OpenParseStore(const RunDetail& detail, std::string& error);
bool DecodeAstNode(PPBStore& store, const ObjectId& id, AstNode& node,
                   std::vector<ObjectId>& childRefs, std::string& error);

// Display helpers.
std::string FormatBytes(std::uint64_t bytes);
std::string FormatObjectId(const ObjectId& id);
std::string RecordTypeName(std::uint16_t type);
std::string HexDump(const std::string& bytes, std::uint64_t baseOffset = 0);
std::string HtmlEscape(const std::string& text);
std::string OneLine(const std::string& text, std::size_t limit = 80);

}  // namespace ppb_reader
