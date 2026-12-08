#include "reader_model.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>

#include "postprover/ast_codec.h"

namespace ppb_reader {
namespace {

constexpr std::uint32_t kEntryMagic = 0x434C5050;     // "PPLC"
constexpr std::uint32_t kManifestMagic = 0x464D5050;  // "PPMF"
constexpr std::uint32_t kCheckpointMagic = 0x4B435050;  // "PPCK"
constexpr std::uint32_t kFormatVersion = 2;
constexpr std::uint32_t kCheckpointVersion = 1;
constexpr std::uint32_t kMaxPathSize = 1u << 20;
constexpr std::uint32_t kMaxExtentCount = 1u << 24;
constexpr std::uint32_t kMaxMetadataSize = 1u << 20;
constexpr std::uint64_t kEntryFixedSize = 48;
constexpr std::uint64_t kMaxLogBytes = 64ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxManifestBytes = 256ull * 1024ull * 1024ull;

constexpr std::uint32_t kPackMagic = 0x50425050;     // "PPBP"
constexpr std::uint32_t kRecordMagic = 0x52425050;   // "PPBR"
constexpr std::uint32_t kTrailerMagic = 0x45425050;  // "PPBE"

std::string ConvertTo_Utf8(const std::filesystem::path& path) { return path.u8string(); }

std::uint16_t ReadLe16(const char* data) {
  return static_cast<std::uint16_t>(static_cast<unsigned char>(data[0]) |
                                    (static_cast<unsigned char>(data[1]) << 8));
}

std::uint32_t ReadLe32(const char* data) {
  std::uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    value |= static_cast<std::uint32_t>(static_cast<unsigned char>(data[i])) << (8 * i);
  }
  return value;
}

std::uint64_t ReadLe64(const char* data) {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    value |= static_cast<std::uint64_t>(static_cast<unsigned char>(data[i])) << (8 * i);
  }
  return value;
}

bool HasPackSuffix(const std::filesystem::path& path) {
  return path.extension() == ".ppb";
}

bool DecodeParseRecord(const char* data, std::size_t available, std::size_t& consumed,
                       ParseRecord& record, std::string& error) {
  consumed = 0;
  if (available < 16) {
    error = "entry is truncated";
    return false;
  }
  if (ReadLe32(data) != kEntryMagic) {
    error = "entry has an invalid magic";
    return false;
  }
  if (ReadLe32(data + 4) != kFormatVersion) {
    error = "entry uses an unsupported version";
    return false;
  }
  const std::uint32_t pathSize = ReadLe32(data + 8);
  if (pathSize > kMaxPathSize) {
    error = "entry has an oversized path";
    return false;
  }
  const std::uint64_t fixedSize = 12ull + pathSize + kEntryFixedSize;
  if (available < fixedSize) {
    error = "entry is truncated";
    return false;
  }
  const char* fixed = data + 12 + pathSize;
  const std::uint32_t status = ReadLe32(fixed + 40);
  if (status > static_cast<std::uint32_t>(postprover::ParseStatus::Skipped)) {
    error = "entry has an invalid status";
    return false;
  }
  const std::uint32_t extentCount = ReadLe32(fixed + 44);
  if (extentCount > kMaxExtentCount) {
    error = "entry has too many extents";
    return false;
  }
  const std::uint64_t totalSize = fixedSize + 16ull * extentCount + 4ull;
  if (available < totalSize) {
    error = "entry is truncated";
    return false;
  }
  const std::uint32_t storedCrc = ReadLe32(data + totalSize - 4);
  const std::uint32_t actualCrc =
      postprover::Compute_Crc32c(data, static_cast<std::size_t>(totalSize - 4));
  if (storedCrc != actualCrc) {
    error = "entry failed its checksum";
    return false;
  }

  record = ParseRecord();
  record.path.assign(data + 12, pathSize);
  record.fingerprint = ReadLe64(fixed);
  record.root = postprover::ObjectId::New_ObjectId(ReadLe64(fixed + 8), ReadLe64(fixed + 16));
  record.tokenCount = ReadLe64(fixed + 24);
  record.errorCount = ReadLe32(fixed + 32);
  record.warningCount = ReadLe32(fixed + 36);
  record.status = static_cast<postprover::ParseStatus>(status);
  record.extents.reserve(extentCount);
  const char* extentData = data + fixedSize;
  for (std::uint32_t i = 0; i < extentCount; ++i) {
    const char* entry = extentData + static_cast<std::size_t>(i) * 16;
    postprover::PackExtent extent;
    extent.packId = ReadLe64(entry);
    extent.endOffset = ReadLe64(entry + 8);
    record.extents.push_back(extent);
  }
  consumed = static_cast<std::size_t>(totalSize);
  return true;
}

bool DecodeCheckpoint(const std::string& data, CheckpointInfo& info, std::string& error) {
  if (data.size() < 40) {
    error = "checkpoint is truncated";
    return false;
  }
  const std::uint32_t storedCrc = ReadLe32(data.data() + data.size() - 4);
  const std::uint32_t actualCrc =
      postprover::Compute_Crc32c(data.data(), data.size() - 4);
  if (storedCrc != actualCrc) {
    error = "checkpoint failed its checksum";
    return false;
  }
  if (ReadLe32(data.data()) != kCheckpointMagic ||
      ReadLe32(data.data() + 4) != kCheckpointVersion) {
    error = "checkpoint has an invalid header";
    return false;
  }
  const std::uint32_t metadataSize = ReadLe32(data.data() + 32);
  if (metadataSize > kMaxMetadataSize || data.size() != 40ull + metadataSize) {
    error = "checkpoint has an invalid metadata size";
    return false;
  }
  info.stateRoot = postprover::ObjectId::New_ObjectId(ReadLe64(data.data() + 8),
                                                      ReadLe64(data.data() + 16));
  info.cursor = ReadLe64(data.data() + 24);
  info.metadata.assign(data.data() + 36, metadataSize);
  info.valid = true;
  return true;
}

bool ScanManifest(const std::filesystem::path& path, std::vector<ParseRecord>& records,
                  std::string& error) {
  std::string data;
  if (!ReadFileBytes(path, data, error, static_cast<std::size_t>(kMaxManifestBytes))) return false;
  if (data.size() < 20) {
    error = "manifest is truncated";
    return false;
  }
  const std::uint32_t storedCrc = ReadLe32(data.data() + data.size() - 4);
  const std::uint32_t actualCrc =
      postprover::Compute_Crc32c(data.data(), data.size() - 4);
  if (storedCrc != actualCrc) {
    error = "manifest failed its checksum";
    return false;
  }
  if (ReadLe32(data.data()) != kManifestMagic || ReadLe32(data.data() + 4) != kFormatVersion) {
    error = "manifest has an invalid header";
    return false;
  }
  const std::uint64_t count = ReadLe64(data.data() + 8);
  records.clear();
  std::size_t offset = 16;
  const std::size_t limit = data.size() - 4;
  for (std::uint64_t i = 0; i < count; ++i) {
    ParseRecord record;
    std::size_t consumed = 0;
    if (offset > limit ||
        !DecodeParseRecord(data.data() + offset, limit - offset, consumed, record, error)) {
      if (error.empty()) error = "manifest is truncated";
      return false;
    }
    records.push_back(std::move(record));
    offset += consumed;
  }
  if (offset != limit) {
    error = "manifest has trailing bytes";
    return false;
  }
  return true;
}

bool ScanLog(const std::filesystem::path& path, ParseLogInfo& info,
             std::vector<ParseRecord>& records, std::string& error) {
  std::error_code ec;
  info.exists = std::filesystem::exists(path, ec);
  if (!info.exists) return true;

  std::string data;
  if (!ReadFileBytes(path, data, error, static_cast<std::size_t>(kMaxLogBytes))) {
    info.truncated = true;
    return false;
  }
  info.fileSize = data.size();

  std::size_t offset = 0;
  while (offset < data.size()) {
    ParseRecord record;
    std::size_t consumed = 0;
    std::string entryError;
    if (!DecodeParseRecord(data.data() + offset, data.size() - offset, consumed, record,
                           entryError)) {
      info.truncated = true;
      info.error = entryError + " at byte " + std::to_string(offset);
      break;
    }
    records.push_back(std::move(record));
    offset += consumed;
    info.validSize = offset;
  }
  info.recordCount = records.size();
  if (!info.truncated && info.validSize != data.size()) info.truncated = true;
  return true;
}

bool ScanPackFile(const std::filesystem::path& path, PackInfo& info) {
  info.path = path;
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    info.error = "cannot open pack";
    return false;
  }
  stream.seekg(0, std::ios::end);
  const std::streamoff end = stream.tellg();
  if (end < 0) {
    info.error = "cannot determine pack size";
    return false;
  }
  info.fileSize = static_cast<std::uint64_t>(end);
  if (info.fileSize < 32) {
    info.error = "pack header is truncated";
    return false;
  }

  char header[32] = {};
  stream.seekg(0, std::ios::beg);
  stream.read(header, sizeof(header));
  if (stream.gcount() != static_cast<std::streamsize>(sizeof(header))) {
    info.error = "pack header is truncated";
    return false;
  }
  if (ReadLe32(header) != kPackMagic) {
    info.error = "pack has an invalid magic";
    return false;
  }
  info.headerOk = true;
  info.version = ReadLe16(header + 4);
  info.declaredPackId = ReadLe64(header + 8);
  info.maxSize = ReadLe64(header + 16);
  if (info.version != 1) {
    info.error = "pack uses an unsupported version " + std::to_string(info.version);
  }

  std::uint64_t offset = 32;
  while (offset + 32 <= info.fileSize) {
    char recordHeader[32] = {};
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    stream.read(recordHeader, sizeof(recordHeader));
    if (stream.gcount() != static_cast<std::streamsize>(sizeof(recordHeader))) {
      info.trailingError = "record header is truncated";
      break;
    }
    const std::uint32_t magic = ReadLe32(recordHeader);
    if (magic == kTrailerMagic) {
      if (offset + 16 <= info.fileSize) {
        char trailer[16] = {};
        stream.read(trailer, sizeof(trailer));
        info.sealed = true;
        info.trailerRecordCount = ReadLe64(trailer + 4);
        const std::uint32_t storedCrc = ReadLe32(trailer + 12);
        const std::uint32_t actualCrc = postprover::Compute_Crc32c(trailer + 4, 8);
        info.trailerCrcOk = storedCrc == actualCrc;
      } else {
        info.trailingError = "pack trailer is truncated";
      }
      break;
    }
    if (magic != kRecordMagic) {
      info.trailingError = "invalid record magic at offset " + std::to_string(offset);
      break;
    }
    const std::uint16_t type = ReadLe16(recordHeader + 20);
    const std::uint16_t flags = ReadLe16(recordHeader + 22);
    const std::uint64_t payloadSize = ReadLe64(recordHeader + 24);
    if (offset + 32 > info.fileSize || payloadSize > info.fileSize - offset - 32) {
      info.trailingError = "record payload exceeds the file at offset " + std::to_string(offset);
      break;
    }
    const std::uint64_t refCountOffset = offset + 32 + payloadSize;
    if (refCountOffset + 4 > info.fileSize) {
      info.trailingError = "record reference count is truncated at offset " +
                           std::to_string(offset);
      break;
    }
    char refCountBytes[4] = {};
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(refCountOffset), std::ios::beg);
    stream.read(refCountBytes, sizeof(refCountBytes));
    if (stream.gcount() != static_cast<std::streamsize>(sizeof(refCountBytes))) {
      info.trailingError = "record reference count is truncated at offset " +
                           std::to_string(offset);
      break;
    }
    const std::uint32_t refCount = ReadLe32(refCountBytes);
    const std::uint64_t totalSize = 40ull + payloadSize + 16ull * refCount;
    if (offset + totalSize > info.fileSize) {
      info.trailingError = "record exceeds the file at offset " + std::to_string(offset);
      break;
    }

    RecordEntry record;
    record.offset = offset;
    record.type = type;
    record.flags = flags;
    record.payloadSize = payloadSize;
    record.refCount = refCount;
    record.totalSize = totalSize;
    info.records.push_back(record);

    if (type == postprover::PPBRecordType::AstNode) ++info.astRecords;
    else if (type == postprover::PPBRecordType::Blob) ++info.blobRecords;
    else if (type == postprover::PPBRecordType::ReportNode) ++info.reportRecords;
    if ((flags & postprover::PPBRecordFlag::ChunkedHeader) != 0) ++info.chunkedHeaders;
    if ((flags & postprover::PPBRecordFlag::ChunkPart) != 0) ++info.chunkParts;

    offset += totalSize;
  }
  return true;
}

RunSummary QuickScan(const std::filesystem::path& workspace) {
  RunSummary summary;
  summary.workspace = workspace;
  summary.name = workspace.filename().u8string();
  if (summary.name.empty()) summary.name = ConvertTo_Utf8(workspace);

  std::error_code ec;
  if (std::filesystem::exists(workspace / "run.state", ec)) {
    summary.hasRunState = postprover::RunState::Read_RunState(workspace, summary.runState,
                                                              summary.runStateError);
  } else {
    summary.runStateError = "run.state is missing";
  }

  const std::filesystem::path manifest = workspace / "parse" / "manifest.bin";
  if (std::filesystem::is_regular_file(manifest, ec)) {
    summary.hasManifest = true;
    summary.manifestSize = std::filesystem::file_size(manifest, ec);
    if (ec) summary.manifestSize = 0;
  }
  const std::filesystem::path log = workspace / "parse" / "parsing.log";
  if (std::filesystem::is_regular_file(log, ec)) {
    summary.hasParsingLog = true;
    summary.logSize = std::filesystem::file_size(log, ec);
    if (ec) summary.logSize = 0;
  }

  const std::filesystem::path packs = workspace / "parse" / "packs";
  if (std::filesystem::is_directory(packs, ec)) {
    for (const auto& entry : std::filesystem::directory_iterator(packs, ec)) {
      if (ec) break;
      if (!entry.is_regular_file()) continue;
      if (!HasPackSuffix(entry.path())) continue;
      const std::uint64_t size = entry.file_size();
      summary.parsePackCount += 1;
      summary.parsePackBytes += size;
    }
  }

  const std::filesystem::path eval = workspace / "eval";
  if (std::filesystem::is_directory(eval, ec)) {
    for (const auto& entry : std::filesystem::directory_iterator(eval, ec)) {
      if (ec) break;
      if (entry.is_directory()) summary.evalCount += 1;
    }
  }
  return summary;
}

void ScanEval(const std::filesystem::path& workspace, std::vector<EvalInfo>& evals) {
  const std::filesystem::path eval = workspace / "eval";
  std::error_code ec;
  if (!std::filesystem::is_directory(eval, ec)) return;

  std::vector<std::filesystem::path> directories;
  for (const auto& entry : std::filesystem::directory_iterator(eval, ec)) {
    if (ec) break;
    if (entry.is_directory()) directories.push_back(entry.path());
  }
  std::sort(directories.begin(), directories.end());

  for (const auto& directory : directories) {
    EvalInfo item;
    item.id = directory.filename().u8string();

    const std::filesystem::path state = directory / "state";
    if (std::filesystem::is_directory(state, ec)) {
      item.hasStateDir = true;
      for (const auto& entry : std::filesystem::directory_iterator(state, ec)) {
        if (ec) break;
        if (!entry.is_regular_file()) continue;
        if (!HasPackSuffix(entry.path())) continue;
        item.statePackCount += 1;
        item.stateBytes += entry.file_size();
        PackInfo pack;
        if (ScanPackFile(entry.path(), pack)) {
          item.stateRecordCount += pack.records.size();
        }
      }
    }

    const std::filesystem::path checkpoint = directory / "checkpoint.bin";
    const std::filesystem::path previous = directory / "checkpoint.prev";
    std::filesystem::path chosen;
    if (std::filesystem::is_regular_file(checkpoint, ec)) chosen = checkpoint;
    else if (std::filesystem::is_regular_file(previous, ec)) chosen = previous;

    if (!chosen.empty()) {
      item.checkpoint.exists = true;
      item.checkpoint.fileSize = std::filesystem::file_size(chosen, ec);
      if (ec) item.checkpoint.fileSize = 0;
      std::string data;
      std::string readError;
      if (ReadFileBytes(chosen, data, readError, kMaxMetadataSize + 4096)) {
        DecodeCheckpoint(data, item.checkpoint, item.checkpoint.error);
      } else {
        item.checkpoint.error = readError;
      }
    }
    evals.push_back(std::move(item));
  }
}

}  // namespace

bool ReadFileBytes(const std::filesystem::path& path, std::string& out, std::string& error,
                   std::size_t maxBytes) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    error = "cannot open '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  stream.seekg(0, std::ios::end);
  const std::streamoff end = stream.tellg();
  if (end < 0) {
    error = "cannot determine the size of '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  std::size_t size = static_cast<std::size_t>(end);
  if (size > maxBytes) size = maxBytes;
  out.resize(size);
  stream.seekg(0, std::ios::beg);
  if (size != 0) {
    stream.read(out.data(), static_cast<std::streamsize>(size));
    if (stream.gcount() != static_cast<std::streamsize>(size)) {
      error = "short read from '" + ConvertTo_Utf8(path) + "'";
      out.clear();
      return false;
    }
  }
  return true;
}

bool ReadRecordBytes(const PackInfo& pack, const RecordEntry& record, std::string& out,
                     bool& crcOk, std::string& error) {
  crcOk = false;
  if (record.totalSize < 40) {
    error = "record size is invalid";
    return false;
  }
  std::ifstream stream(pack.path, std::ios::binary);
  if (!stream.is_open()) {
    error = "cannot open '" + ConvertTo_Utf8(pack.path) + "'";
    return false;
  }
  stream.seekg(static_cast<std::streamoff>(record.offset), std::ios::beg);
  if (!stream) {
    error = "cannot seek to record offset";
    return false;
  }
  out.resize(static_cast<std::size_t>(record.totalSize));
  stream.read(out.data(), static_cast<std::streamsize>(out.size()));
  if (stream.gcount() != static_cast<std::streamsize>(out.size())) {
    error = "short read of pack record";
    out.clear();
    return false;
  }
  const std::uint32_t storedCrc = ReadLe32(out.data() + out.size() - 4);
  const std::uint32_t actualCrc =
      postprover::Compute_Crc32c(out.data(), out.size() - 4);
  crcOk = storedCrc == actualCrc;
  return true;
}

bool ScanRoot(const std::filesystem::path& root, std::vector<RunSummary>& runs,
              std::string& error) {
  std::error_code ec;
  if (!std::filesystem::is_directory(root, ec)) {
    error = "not a directory: '" + ConvertTo_Utf8(root) + "'";
    return false;
  }

  const auto looksLikeWorkspace = [](const std::filesystem::path& directory) {
    std::error_code inner;
    return std::filesystem::exists(directory / "run.state", inner) ||
           std::filesystem::is_directory(directory / "parse", inner) ||
           std::filesystem::is_directory(directory / "eval", inner);
  };

  runs.clear();
  if (looksLikeWorkspace(root)) {
    RunSummary summary = QuickScan(root);
    summary.name = root.filename().u8string();
    runs.push_back(std::move(summary));
    return true;
  }

  // Discover run workspaces recursively: tmp may contain grouping folders such
  // as tmp/vp-vnp/vp-vnp-<runId>.
  constexpr int kMaxDepth = 4;
  struct Pending {
    std::filesystem::path path;
    int depth = 0;
  };
  std::vector<Pending> pending;
  for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
    if (ec) break;
    if (entry.is_directory()) pending.push_back(Pending{entry.path(), 0});
  }
  while (!pending.empty()) {
    const Pending current = pending.back();
    pending.pop_back();
    if (looksLikeWorkspace(current.path)) {
      RunSummary summary = QuickScan(current.path);
      const std::filesystem::path relative = current.path.lexically_relative(root);
      summary.name = relative.empty() ? current.path.filename().u8string() : relative.u8string();
      runs.push_back(std::move(summary));
      continue;
    }
    if (current.depth >= kMaxDepth) continue;
    for (const auto& entry : std::filesystem::directory_iterator(current.path, ec)) {
      if (ec) break;
      if (entry.is_directory()) {
        pending.push_back(Pending{entry.path(), current.depth + 1});
      }
    }
  }

  std::sort(runs.begin(), runs.end(), [](const RunSummary& left, const RunSummary& right) {
    std::error_code leftError;
    std::error_code rightError;
    const auto leftTime = std::filesystem::last_write_time(left.workspace, leftError);
    const auto rightTime = std::filesystem::last_write_time(right.workspace, rightError);
    if (!leftError && !rightError && leftTime != rightTime) return leftTime > rightTime;
    return left.name > right.name;
  });

  if (runs.empty()) {
    error = "no run workspaces found under '" + ConvertTo_Utf8(root) + "'";
  }
  return true;
}

bool LoadRun(const std::filesystem::path& workspace, RunDetail& detail, std::string& error) {
  std::error_code ec;
  if (!std::filesystem::is_directory(workspace, ec)) {
    error = "not a directory: '" + ConvertTo_Utf8(workspace) + "'";
    return false;
  }

  detail = RunDetail();
  detail.summary = QuickScan(workspace);

  std::string ignored;
  ReadFileBytes(workspace / "run.state", detail.runStateRaw, ignored, 1ull * 1024ull * 1024ull);

  const std::filesystem::path config = workspace / "config.snapshot";
  if (std::filesystem::is_regular_file(config, ec)) {
    detail.hasConfigSnapshot = true;
    detail.configSnapshotSize = std::filesystem::file_size(config, ec);
    if (ec) detail.configSnapshotSize = 0;
    ReadFileBytes(config, detail.configSnapshot, ignored, 4ull * 1024ull * 1024ull);
  }

  const std::filesystem::path log = workspace / "parse" / "parsing.log";
  std::vector<ParseRecord> logRecords;
  std::string logError;
  ScanLog(log, detail.logInfo, logRecords, logError);
  if (detail.logInfo.error.empty()) detail.logInfo.error = logError;

  const std::filesystem::path manifest = workspace / "parse" / "manifest.bin";
  std::vector<ParseRecord> manifestRecords;
  if (std::filesystem::is_regular_file(manifest, ec)) {
    std::string manifestError;
    detail.manifestValid = ScanManifest(manifest, manifestRecords, manifestError);
    detail.manifestRecordCount = manifestRecords.size();
    if (!detail.manifestValid) detail.manifestError = manifestError;
  }

  if (detail.manifestValid) {
    detail.records = std::move(manifestRecords);
    detail.recordSource = "manifest.bin";
  } else if (detail.logInfo.exists) {
    detail.records = std::move(logRecords);
    detail.recordSource = "parsing.log";
  } else {
    detail.recordSource = "none";
  }

  for (const auto& record : detail.records) {
    detail.fileCount += 1;
    detail.totalTokens += record.tokenCount;
    detail.totalErrors += record.errorCount;
    detail.totalWarnings += record.warningCount;
    switch (record.status) {
      case postprover::ParseStatus::Ok: detail.okCount += 1; break;
      case postprover::ParseStatus::Failed: detail.failedCount += 1; break;
      case postprover::ParseStatus::Skipped: detail.skippedCount += 1; break;
    }
  }

  const std::filesystem::path packs = workspace / "parse" / "packs";
  std::vector<std::filesystem::path> packFiles;
  if (std::filesystem::is_directory(packs, ec)) {
    for (const auto& entry : std::filesystem::directory_iterator(packs, ec)) {
      if (ec) break;
      if (!entry.is_regular_file()) continue;
      if (!HasPackSuffix(entry.path())) continue;
      packFiles.push_back(entry.path());
    }
  }
  std::sort(packFiles.begin(), packFiles.end());
  for (const auto& packFile : packFiles) {
    PackInfo pack;
    ScanPackFile(packFile, pack);
    detail.parsePacks.push_back(std::move(pack));
  }

  ScanEval(workspace, detail.evals);
  return true;
}

std::unique_ptr<PPBStore> OpenParseStore(const RunDetail& detail, std::string& error) {
  postprover::PPBStoreOptions options;
  options.directory = detail.summary.workspace / "parse" / "packs";
  options.readOnly = true;
  return PPBStore::Open_Store(options, error);
}

bool DecodeAstNode(PPBStore& store, const ObjectId& id, AstNode& node,
                   std::vector<ObjectId>& childRefs, std::string& error) {
  std::string payload;
  childRefs.clear();
  if (!store.Read_Object(id, payload, childRefs, error)) return false;
  return postprover::AstCodec::Decode_Node(payload, childRefs, node, error);
}

std::string FormatBytes(std::uint64_t bytes) {
  if (bytes < 1024) return std::to_string(bytes) + " B";
  static const char* units[] = {"KB", "MB", "GB", "TB"};
  double value = static_cast<double>(bytes) / 1024.0;
  int unit = 0;
  while (value >= 1024.0 && unit < 3) {
    value /= 1024.0;
    ++unit;
  }
  std::ostringstream stream;
  stream << std::fixed << std::setprecision(value >= 100.0 ? 0 : 1) << value << ' ' << units[unit];
  return stream.str();
}

std::string FormatObjectId(const ObjectId& id) {
  if (!id.Test_Valid()) return "(none)";
  return "p" + std::to_string(id.Get_PackId()) + ":" + std::to_string(id.Get_Offset());
}

std::string RecordTypeName(std::uint16_t type) {
  switch (type) {
    case postprover::PPBRecordType::Blob: return "Blob";
    case postprover::PPBRecordType::AstNode: return "AstNode";
    case postprover::PPBRecordType::ReportNode: return "ReportNode";
    default: return "Type" + std::to_string(type);
  }
}

std::string HexDump(const std::string& bytes, std::uint64_t baseOffset) {
  std::ostringstream stream;
  const std::size_t width = 16;
  for (std::size_t offset = 0; offset < bytes.size(); offset += width) {
    char address[32];
    std::snprintf(address, sizeof(address), "%08llx",
                  static_cast<unsigned long long>(baseOffset + offset));
    stream << address << "  ";
    for (std::size_t i = 0; i < width; ++i) {
      if (offset + i < bytes.size()) {
        char byte[4];
        std::snprintf(byte, sizeof(byte), "%02x",
                      static_cast<unsigned char>(bytes[offset + i]));
        stream << byte;
      } else {
        stream << "  ";
      }
      if (i == 7) stream << ' ';
      stream << ' ';
    }
    stream << " |";
    for (std::size_t i = 0; i < width && offset + i < bytes.size(); ++i) {
      const unsigned char c = static_cast<unsigned char>(bytes[offset + i]);
      stream << (c >= 32 && c < 127 ? static_cast<char>(c) : '.');
    }
    stream << "|\n";
  }
  return stream.str();
}

std::string HtmlEscape(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      default: out.push_back(c); break;
    }
  }
  return out;
}

std::string OneLine(const std::string& text, std::size_t limit) {
  std::string out;
  out.reserve(std::min(text.size(), limit) + 3);
  std::size_t used = 0;
  bool truncated = false;
  std::size_t index = 0;
  while (index < text.size()) {
    const unsigned char lead = static_cast<unsigned char>(text[index]);
    std::size_t length = 1;
    if ((lead & 0x80u) != 0) {
      if ((lead & 0xE0u) == 0xC0u) length = 2;
      else if ((lead & 0xF0u) == 0xE0u) length = 3;
      else if ((lead & 0xF8u) == 0xF0u) length = 4;
      if (index + length > text.size()) length = 1;
    }
    if (used + length > limit) {
      truncated = true;
      break;
    }
    if (length == 1 && (lead == '\n' || lead == '\r' || lead == '\t')) {
      out.push_back(' ');
    } else {
      out.append(text, index, length);
    }
    used += length;
    index += length;
  }
  if (truncated) out += "...";
  return out;
}

}  // namespace ppb_reader
