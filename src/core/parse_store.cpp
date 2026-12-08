#include "postprover/parse_store.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <system_error>

#include "postprover/ast_codec.h"

namespace postprover {
namespace {

constexpr std::uint32_t kEntryMagic = 0x434C5050;    // "PPLC"
constexpr std::uint32_t kManifestMagic = 0x464D5050;  // "PPMF"
constexpr std::uint32_t kFormatVersion = 2;
constexpr std::uint32_t kMaxPathSize = 1u << 20;
constexpr std::uint32_t kMaxExtentCount = 1u << 24;
constexpr std::uint64_t kEntryFixedSize = 48;  // fields after the path

std::string ConvertTo_Utf8(const std::filesystem::path& path) { return path.u8string(); }

void Append_U32(std::string& out, std::uint32_t value) {
  char buffer[4];
  for (int i = 0; i < 4; ++i) buffer[i] = static_cast<char>((value >> (8 * i)) & 0xFFu);
  out.append(buffer, sizeof(buffer));
}

void Append_U64(std::string& out, std::uint64_t value) {
  char buffer[8];
  for (int i = 0; i < 8; ++i) buffer[i] = static_cast<char>((value >> (8 * i)) & 0xFFu);
  out.append(buffer, sizeof(buffer));
}

std::uint32_t Get_U32(const char* in) {
  std::uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    value |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[i])) << (8 * i);
  }
  return value;
}

std::uint64_t Get_U64(const char* in) {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    value |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[i])) << (8 * i);
  }
  return value;
}

void Append_Entry(std::string& out, const ParseRecord& record) {
  const std::size_t start = out.size();
  Append_U32(out, kEntryMagic);
  Append_U32(out, kFormatVersion);
  Append_U32(out, static_cast<std::uint32_t>(record.path.size()));
  out.append(record.path);
  Append_U64(out, record.fingerprint);
  Append_U64(out, record.root.Get_PackId());
  Append_U64(out, record.root.Get_Offset());
  Append_U64(out, record.tokenCount);
  Append_U32(out, record.errorCount);
  Append_U32(out, record.warningCount);
  Append_U32(out, static_cast<std::uint32_t>(record.status));
  Append_U32(out, static_cast<std::uint32_t>(record.extents.size()));
  for (const auto& extent : record.extents) {
    Append_U64(out, extent.packId);
    Append_U64(out, extent.endOffset);
  }
  const std::uint32_t crc = Compute_Crc32c(out.data() + start, out.size() - start);
  Append_U32(out, crc);
}

bool Decode_Entry(const char* data, std::size_t available, std::size_t& consumed,
                  ParseRecord& record, std::string& error) {
  consumed = 0;
  if (available < 16) {
    error = "parse log entry is truncated";
    return false;
  }
  if (Get_U32(data) != kEntryMagic) {
    error = "parse log entry has an invalid magic";
    return false;
  }
  if (Get_U32(data + 4) != kFormatVersion) {
    error = "parse log entry uses an unsupported version";
    return false;
  }
  const std::uint32_t pathSize = Get_U32(data + 8);
  if (pathSize > kMaxPathSize) {
    error = "parse log entry has an oversized path";
    return false;
  }
  const std::uint64_t fixedSize = 12ull + pathSize + kEntryFixedSize;
  if (available < fixedSize) {
    error = "parse log entry is truncated";
    return false;
  }
  const char* fixed = data + 12 + pathSize;
  const std::uint32_t status = Get_U32(fixed + 40);
  if (status > static_cast<std::uint32_t>(ParseStatus::Skipped)) {
    error = "parse log entry has an invalid status";
    return false;
  }
  const std::uint32_t extentCount = Get_U32(fixed + 44);
  if (extentCount > kMaxExtentCount) {
    error = "parse log entry has too many extents";
    return false;
  }
  const std::uint64_t totalSize = fixedSize + 16ull * extentCount + 4ull;
  if (available < totalSize) {
    error = "parse log entry is truncated";
    return false;
  }
  const std::uint32_t storedCrc = Get_U32(data + totalSize - 4);
  const std::uint32_t actualCrc =
      Compute_Crc32c(data, static_cast<std::size_t>(totalSize - 4));
  if (storedCrc != actualCrc) {
    error = "parse log entry failed its checksum";
    return false;
  }

  record = ParseRecord();
  record.path.assign(data + 12, pathSize);
  record.fingerprint = Get_U64(fixed);
  record.root = ObjectId::New_ObjectId(Get_U64(fixed + 8), Get_U64(fixed + 16));
  record.tokenCount = Get_U64(fixed + 24);
  record.errorCount = Get_U32(fixed + 32);
  record.warningCount = Get_U32(fixed + 36);
  record.status = static_cast<ParseStatus>(status);
  record.extents.reserve(extentCount);
  const char* extentData = data + fixedSize;
  for (std::uint32_t i = 0; i < extentCount; ++i) {
    const char* entry = extentData + static_cast<std::size_t>(i) * 16;
    PackExtent extent;
    extent.packId = Get_U64(entry);
    extent.endOffset = Get_U64(entry + 8);
    record.extents.push_back(extent);
  }
  consumed = static_cast<std::size_t>(totalSize);
  return true;
}

struct LogScanResult {
  std::vector<ParseRecord> records;
  std::uint64_t validSize = 0;
  std::uint64_t fileSize = 0;
};

LogScanResult Scan_Log(const std::filesystem::path& path, std::string& error) {
  LogScanResult result;
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) return result;
  stream.seekg(0, std::ios::end);
  const std::streamoff end = stream.tellg();
  if (end <= 0) return result;
  result.fileSize = static_cast<std::uint64_t>(end);
  stream.seekg(0, std::ios::beg);

  while (true) {
    const std::streamoff position = stream.tellg();
    char prefix[12] = {};
    stream.read(prefix, sizeof(prefix));
    if (stream.gcount() == 0) break;
    if (stream.gcount() != static_cast<std::streamsize>(sizeof(prefix))) {
      error = "parse log ends with a partial entry";
      break;
    }
    const std::uint32_t pathSize = Get_U32(prefix + 8);
    if (Get_U32(prefix) != kEntryMagic || Get_U32(prefix + 4) != kFormatVersion ||
        pathSize > kMaxPathSize) {
      error = "parse log ends with an invalid entry";
      break;
    }
    std::string entry(prefix, sizeof(prefix));
    entry.resize(sizeof(prefix) + pathSize + kEntryFixedSize);
    stream.read(entry.data() + sizeof(prefix),
                static_cast<std::streamsize>(pathSize + kEntryFixedSize));
    if (stream.gcount() != static_cast<std::streamsize>(pathSize + kEntryFixedSize)) {
      error = "parse log ends with a partial entry";
      break;
    }
    const char* fixed = entry.data() + sizeof(prefix) + pathSize;
    const std::uint32_t extentCount = Get_U32(fixed + 44);
    if (extentCount > kMaxExtentCount) {
      error = "parse log ends with an invalid entry";
      break;
    }
    const std::size_t extentBytes = static_cast<std::size_t>(extentCount) * 16;
    entry.resize(entry.size() + extentBytes);
    if (extentBytes != 0) {
      stream.read(entry.data() + entry.size() - extentBytes,
                  static_cast<std::streamsize>(extentBytes));
      if (stream.gcount() != static_cast<std::streamsize>(extentBytes)) {
        error = "parse log ends with a partial entry";
        break;
      }
    }
    char crcBytes[4] = {};
    stream.read(crcBytes, sizeof(crcBytes));
    if (stream.gcount() != static_cast<std::streamsize>(sizeof(crcBytes))) {
      error = "parse log ends with a partial entry";
      break;
    }
    entry.append(crcBytes, sizeof(crcBytes));

    ParseRecord record;
    std::size_t consumed = 0;
    std::string entryError;
    if (!Decode_Entry(entry.data(), entry.size(), consumed, record, entryError)) {
      error = entryError;
      break;
    }
    result.records.push_back(std::move(record));
    result.validSize = static_cast<std::uint64_t>(position) + entry.size();
    if (!stream) break;
  }
  if (error.empty()) error.clear();
  return result;
}

bool ConvertFrom_PackFileName(const std::string& name, std::uint64_t& packId) {
  const std::string prefix = "p-";
  const std::string suffix = ".ppb";
  if (name.size() != prefix.size() + 12 + suffix.size()) return false;
  if (name.compare(0, prefix.size(), prefix) != 0) return false;
  if (name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
  std::uint64_t value = 0;
  for (std::size_t i = prefix.size(); i < prefix.size() + 12; ++i) {
    const char c = name[i];
    if (c < '0' || c > '9') return false;
    value = value * 10 + static_cast<std::uint64_t>(c - '0');
  }
  packId = value;
  return true;
}

}  // namespace

std::uint64_t Compute_Fingerprint(const std::string& text) {
  std::uint64_t hash = 1469598103934665603ull;
  for (unsigned char c : text) {
    hash ^= static_cast<std::uint64_t>(c);
    hash *= 1099511628211ull;
  }
  return hash;
}

// ---------------------------------------------------------------------------
// ParseLog
// ---------------------------------------------------------------------------

std::unique_ptr<ParseLog> ParseLog::Open_Log(const std::filesystem::path& path, bool readOnly,
                                             std::string& error) {
  auto log = std::unique_ptr<ParseLog>(new ParseLog());
  log->path_ = path;
  std::string scanError;
  LogScanResult scan = Scan_Log(path, scanError);
  log->records_ = std::move(scan.records);

  if (!readOnly && scan.fileSize != 0 && scan.validSize < scan.fileSize) {
    std::error_code ec;
    std::filesystem::resize_file(path, scan.validSize, ec);
    if (ec) {
      error = "cannot drop the truncated tail of '" + ConvertTo_Utf8(path) + "': " + ec.message();
      return nullptr;
    }
  }
  if (readOnly) {
    if (!std::filesystem::exists(path)) {
      error = "parse log '" + ConvertTo_Utf8(path) + "' does not exist";
      return nullptr;
    }
    return log;
  }
  std::error_code ec;
  if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    error = "cannot create the parse log directory '" + ConvertTo_Utf8(path.parent_path()) +
            "': " + ec.message();
    return nullptr;
  }
  log->stream_.open(path, std::ios::binary | std::ios::app);
  if (!log->stream_.is_open()) {
    error = "cannot open parse log '" + ConvertTo_Utf8(path) + "'";
    return nullptr;
  }
  return log;
}

bool ParseLog::Append_Record(const ParseRecord& record, std::string& error) {
  if (!stream_.is_open()) {
    error = "parse log '" + ConvertTo_Utf8(path_) + "' is not writable";
    return false;
  }
  std::string entry;
  entry.reserve(record.path.size() + 64 + record.extents.size() * 16);
  Append_Entry(entry, record);
  stream_.write(entry.data(), static_cast<std::streamsize>(entry.size()));
  stream_.flush();
  if (!stream_) {
    error = "failed to append to parse log '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  records_.push_back(record);
  return true;
}

bool ParseLog::Flush_Log(std::string& error) {
  if (!stream_.is_open()) return true;
  stream_.flush();
  if (!stream_) {
    error = "failed to flush parse log '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// ParseStore
// ---------------------------------------------------------------------------

std::unique_ptr<ParseStore> ParseStore::Create_Store(const Options& options, std::string& error) {
  if (options.directory.empty()) {
    error = "parse store directory is empty";
    return nullptr;
  }
  std::error_code ec;
  std::filesystem::create_directories(Get_PackDirectory(options.directory), ec);
  if (ec) {
    error = "cannot create parse store '" + ConvertTo_Utf8(options.directory) + "': " + ec.message();
    return nullptr;
  }
  PPBStoreOptions objectOptions;
  objectOptions.directory = Get_PackDirectory(options.directory);
  objectOptions.packSize = options.packSize;
  auto objects = PPBStore::Create_Store(objectOptions, error);
  if (!objects) return nullptr;
  auto log = ParseLog::Open_Log(Get_LogPath(options.directory), false, error);
  if (!log) return nullptr;

  auto store = std::unique_ptr<ParseStore>(new ParseStore());
  store->directory_ = options.directory;
  store->objects_ = std::move(objects);
  store->log_ = std::move(log);
  return store;
}

std::unique_ptr<ParseStore> ParseStore::Open_Store(const Options& options, std::string& error) {
  if (options.directory.empty()) {
    error = "parse store directory is empty";
    return nullptr;
  }
  PPBStoreOptions objectOptions;
  objectOptions.directory = Get_PackDirectory(options.directory);
  objectOptions.packSize = options.packSize;
  objectOptions.readOnly = true;
  auto objects = PPBStore::Open_Store(objectOptions, error);
  if (!objects) return nullptr;
  auto log = ParseLog::Open_Log(Get_LogPath(options.directory), true, error);
  if (!log) return nullptr;

  auto store = std::unique_ptr<ParseStore>(new ParseStore());
  store->directory_ = options.directory;
  store->objects_ = std::move(objects);
  store->log_ = std::move(log);
  return store;
}

ObjectId ParseStore::Commit_File(const std::string& path, std::uint64_t fingerprint,
                                 const AstNode& ast, std::uint64_t tokenCount, ParseStatus status,
                                 std::string& error, std::uint32_t errorCount,
                                 std::uint32_t warningCount) {
  if (frozen_) {
    error = "parse store '" + ConvertTo_Utf8(directory_) + "' is frozen";
    return ObjectId();
  }
  ParseRecord record;
  record.path = path;
  record.fingerprint = fingerprint;
  record.tokenCount = tokenCount;
  record.errorCount = errorCount;
  record.warningCount = warningCount;
  record.status = status;

  if (!ast.Test_Empty()) {
    objects_->Begin_Batch();
    record.root = AstCodec::Write_Tree(ast, *objects_, error);
    if (!record.root.Test_Valid() && status == ParseStatus::Ok) return ObjectId();
    if (!record.root.Test_Valid()) error.clear();
    record.extents = objects_->Get_BatchExtent();
  }
  if (!log_->Append_Record(record, error)) return ObjectId();
  return record.root;
}

bool ParseStore::Seal_And_Freeze(std::string& error) {
  if (frozen_) return true;
  if (!log_->Flush_Log(error)) return false;
  if (!Write_Manifest(Get_ManifestPath(directory_), log_->Get_RecordList(), error)) return false;
  if (!objects_->Seal_Store(error)) return false;
  frozen_ = true;
  return true;
}

bool ParseStore::Write_Manifest(const std::filesystem::path& path,
                                const std::vector<ParseRecord>& records, std::string& error) {
  std::string data;
  data.reserve(records.size() * 128 + 32);
  Append_U32(data, kManifestMagic);
  Append_U32(data, kFormatVersion);
  Append_U64(data, records.size());
  for (const auto& record : records) Append_Entry(data, record);
  Append_U32(data, Compute_Crc32c(data.data(), data.size()));

  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream.is_open()) {
    error = "cannot write manifest '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  stream.write(data.data(), static_cast<std::streamsize>(data.size()));
  stream.flush();
  if (!stream) {
    error = "failed while writing manifest '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  return true;
}

bool ParseStore::Read_Manifest(const std::filesystem::path& path,
                               std::vector<ParseRecord>& records, std::string& error) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    error = "cannot open manifest '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  std::string data((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  if (data.size() < 20) {
    error = "manifest '" + ConvertTo_Utf8(path) + "' is truncated";
    return false;
  }
  const std::uint32_t storedCrc = Get_U32(data.data() + data.size() - 4);
  const std::uint32_t actualCrc =
      Compute_Crc32c(data.data(), data.size() - 4);
  if (storedCrc != actualCrc) {
    error = "manifest '" + ConvertTo_Utf8(path) + "' failed its checksum";
    return false;
  }
  if (Get_U32(data.data()) != kManifestMagic || Get_U32(data.data() + 4) != kFormatVersion) {
    error = "manifest '" + ConvertTo_Utf8(path) + "' has an invalid header";
    return false;
  }
  const std::uint64_t count = Get_U64(data.data() + 8);
  records.clear();
  std::size_t offset = 16;
  const std::size_t limit = data.size() - 4;
  for (std::uint64_t i = 0; i < count; ++i) {
    ParseRecord record;
    std::size_t consumed = 0;
    if (offset > limit || !Decode_Entry(data.data() + offset, limit - offset, consumed, record, error)) {
      if (error.empty()) error = "manifest '" + ConvertTo_Utf8(path) + "' is truncated";
      return false;
    }
    records.push_back(std::move(record));
    offset += consumed;
  }
  if (offset != limit) {
    error = "manifest '" + ConvertTo_Utf8(path) + "' has trailing bytes";
    return false;
  }
  return true;
}

bool ParseStore::Recover_Store(const std::filesystem::path& directory, std::string& error) {
  std::error_code ec;
  if (std::filesystem::exists(Get_ManifestPath(directory), ec)) return true;
  const std::filesystem::path logPath = Get_LogPath(directory);
  if (!std::filesystem::exists(logPath, ec)) return true;

  auto log = ParseLog::Open_Log(logPath, false, error);
  if (!log) return false;

  std::map<std::uint64_t, std::uint64_t> committedEnd;
  for (const auto& record : log->Get_RecordList()) {
    for (const auto& extent : record.extents) {
      std::uint64_t& end = committedEnd[extent.packId];
      end = std::max(end, extent.endOffset);
    }
  }

  const std::filesystem::path packDirectory = Get_PackDirectory(directory);
  std::vector<std::filesystem::path> orphans;
  if (std::filesystem::is_directory(packDirectory, ec)) {
    for (const auto& entry : std::filesystem::directory_iterator(packDirectory, ec)) {
      if (ec) break;
      if (!entry.is_regular_file()) continue;
      std::uint64_t packId = 0;
      if (!ConvertFrom_PackFileName(entry.path().filename().string(), packId)) continue;
      auto found = committedEnd.find(packId);
      if (found == committedEnd.end()) {
        orphans.push_back(entry.path());
        continue;
      }
      if (!PPBPack::Truncate_Pack(entry.path(), found->second, error)) return false;
    }
    if (ec) {
      error = "cannot scan pack directory '" + ConvertTo_Utf8(packDirectory) + "': " + ec.message();
      return false;
    }
  }
  for (const auto& orphan : orphans) {
    std::error_code removeError;
    std::filesystem::remove(orphan, removeError);
  }
  return true;
}

}  // namespace postprover
