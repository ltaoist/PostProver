#include "core/report_store.h"

#include <algorithm>
#include <functional>
#include <set>
#include <system_error>

namespace postprover {
namespace {

constexpr std::uint32_t kEntryMagic = 0x4A525050;    // "PPRJ"
constexpr std::uint32_t kManifestMagic = 0x4D525050;  // "PPRM"
constexpr std::uint32_t kFormatVersion = 1;
constexpr std::uint32_t kMaxTextSize = 1u << 24;
constexpr std::uint32_t kMaxEntryCount = 1u << 20;
constexpr std::uint64_t kEntryFixedSize = 24;  // root, attempt, extent count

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

std::string Encode_Node(const ReportNode& node) {
  std::string out;
  out.reserve(20 + node.name.size() + node.title.size() + node.content.size());
  Append_U32(out, kFormatVersion);
  Append_U32(out, static_cast<std::uint32_t>(node.name.size()));
  Append_U32(out, static_cast<std::uint32_t>(node.title.size()));
  Append_U64(out, static_cast<std::uint64_t>(node.content.size()));
  out.append(node.name);
  out.append(node.title);
  out.append(node.content);
  return out;
}

bool Decode_Node(const std::string& payload, ReportNode& node, std::string& error) {
  node = ReportNode();
  if (payload.size() < 20) {
    error = "report node record is truncated";
    return false;
  }
  const char* data = payload.data();
  if (Get_U32(data) != kFormatVersion) {
    error = "report node record uses an unsupported version";
    return false;
  }
  const std::uint32_t nameSize = Get_U32(data + 4);
  const std::uint32_t titleSize = Get_U32(data + 8);
  const std::uint64_t contentSize = Get_U64(data + 12);
  if (nameSize > kMaxTextSize || titleSize > kMaxTextSize ||
      contentSize > static_cast<std::uint64_t>(kMaxTextSize) * 64ull) {
    error = "report node record has oversized fields";
    return false;
  }
  const std::uint64_t total = 20ull + nameSize + titleSize + contentSize;
  if (payload.size() < total) {
    error = "report node record is truncated";
    return false;
  }
  std::size_t offset = 20;
  node.name.assign(payload.data() + offset, nameSize);
  offset += nameSize;
  node.title.assign(payload.data() + offset, titleSize);
  offset += titleSize;
  node.content.assign(payload.data() + offset, static_cast<std::size_t>(contentSize));
  return true;
}

std::string Make_Signature(const ReportNode& node, const std::vector<ObjectId>& children) {
  std::string out;
  out.reserve(node.name.size() + node.title.size() + node.content.size() + children.size() * 24 + 32);
  out += std::to_string(node.name.size());
  out.push_back(':');
  out += node.name;
  out += std::to_string(node.title.size());
  out.push_back(':');
  out += node.title;
  out += std::to_string(node.content.size());
  out.push_back(':');
  out += node.content;
  for (const auto& child : children) {
    out += std::to_string(child.Get_PackId());
    out.push_back('@');
    out += std::to_string(child.Get_Offset());
    out.push_back(',');
  }
  return out;
}

void Encode_Entry(std::string& out, const ReportLogEntry& entry) {
  const std::size_t start = out.size();
  Append_U32(out, kEntryMagic);
  Append_U32(out, kFormatVersion);
  Append_U32(out, static_cast<std::uint32_t>(entry.evaluatorId.size()));
  out.append(entry.evaluatorId);
  Append_U64(out, entry.root.Get_PackId());
  Append_U64(out, entry.root.Get_Offset());
  Append_U32(out, entry.attempt);
  Append_U32(out, static_cast<std::uint32_t>(entry.extents.size()));
  for (const auto& extent : entry.extents) {
    Append_U64(out, extent.packId);
    Append_U64(out, extent.endOffset);
  }
  const std::uint32_t crc = Compute_Crc32c(out.data() + start, out.size() - start);
  Append_U32(out, crc);
}

bool Decode_Entry(const char* data, std::size_t available, std::size_t& consumed,
                  ReportLogEntry& entry, std::string& error) {
  consumed = 0;
  if (available < 16) {
    error = "report log entry is truncated";
    return false;
  }
  if (Get_U32(data) != kEntryMagic || Get_U32(data + 4) != kFormatVersion) {
    error = "report log entry has an invalid header";
    return false;
  }
  const std::uint32_t idSize = Get_U32(data + 8);
  if (idSize > kMaxTextSize) {
    error = "report log entry has an oversized evaluator id";
    return false;
  }
  const std::uint64_t fixedSize = 12ull + idSize + kEntryFixedSize;
  if (available < fixedSize) {
    error = "report log entry is truncated";
    return false;
  }
  const char* fixed = data + 12 + idSize;
  const std::uint32_t extentCount = Get_U32(fixed + 20);
  if (extentCount > kMaxEntryCount) {
    error = "report log entry has too many extents";
    return false;
  }
  const std::uint64_t totalSize = fixedSize + 16ull * extentCount + 4ull;
  if (available < totalSize) {
    error = "report log entry is truncated";
    return false;
  }
  const std::uint32_t storedCrc = Get_U32(data + totalSize - 4);
  const std::uint32_t actualCrc = Compute_Crc32c(data, static_cast<std::size_t>(totalSize - 4));
  if (storedCrc != actualCrc) {
    error = "report log entry failed its checksum";
    return false;
  }
  entry = ReportLogEntry();
  entry.evaluatorId.assign(data + 12, idSize);
  entry.root = ObjectId::New_ObjectId(Get_U64(fixed), Get_U64(fixed + 8));
  entry.attempt = Get_U32(fixed + 16);
  entry.extents.reserve(extentCount);
  const char* extentData = data + fixedSize;
  for (std::uint32_t i = 0; i < extentCount; ++i) {
    const char* item = extentData + static_cast<std::size_t>(i) * 16;
    PackExtent extent;
    extent.packId = Get_U64(item);
    extent.endOffset = Get_U64(item + 8);
    entry.extents.push_back(extent);
  }
  consumed = static_cast<std::size_t>(totalSize);
  return true;
}

struct LogScanResult {
  std::vector<ReportLogEntry> entries;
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
      error = "report log ends with a partial entry";
      break;
    }
    const std::uint32_t idSize = Get_U32(prefix + 8);
    if (Get_U32(prefix) != kEntryMagic || Get_U32(prefix + 4) != kFormatVersion ||
        idSize > kMaxTextSize) {
      error = "report log ends with an invalid entry";
      break;
    }
    std::string entry(prefix, sizeof(prefix));
    entry.resize(sizeof(prefix) + idSize + kEntryFixedSize);
    stream.read(entry.data() + sizeof(prefix),
                static_cast<std::streamsize>(idSize + kEntryFixedSize));
    if (stream.gcount() != static_cast<std::streamsize>(idSize + kEntryFixedSize)) {
      error = "report log ends with a partial entry";
      break;
    }
    const char* fixed = entry.data() + sizeof(prefix) + idSize;
    const std::uint32_t extentCount = Get_U32(fixed + 20);
    if (extentCount > kMaxEntryCount) {
      error = "report log ends with an invalid entry";
      break;
    }
    const std::size_t extentBytes = static_cast<std::size_t>(extentCount) * 16;
    entry.resize(entry.size() + extentBytes);
    if (extentBytes != 0) {
      stream.read(entry.data() + entry.size() - extentBytes,
                  static_cast<std::streamsize>(extentBytes));
      if (stream.gcount() != static_cast<std::streamsize>(extentBytes)) {
        error = "report log ends with a partial entry";
        break;
      }
    }
    char crcBytes[4] = {};
    stream.read(crcBytes, sizeof(crcBytes));
    if (stream.gcount() != static_cast<std::streamsize>(sizeof(crcBytes))) {
      error = "report log ends with a partial entry";
      break;
    }
    entry.append(crcBytes, sizeof(crcBytes));

    ReportLogEntry decoded;
    std::size_t consumed = 0;
    std::string entryError;
    if (!Decode_Entry(entry.data(), entry.size(), consumed, decoded, entryError)) {
      error = entryError;
      break;
    }
    result.entries.push_back(std::move(decoded));
    result.validSize = static_cast<std::uint64_t>(position) + entry.size();
    if (!stream) break;
  }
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

bool Recover_Packs(const std::filesystem::path& directory,
                   const std::vector<ReportLogEntry>& entries, std::string& error) {
  std::map<std::uint64_t, std::uint64_t> highWater;
  for (const auto& entry : entries) {
    for (const auto& extent : entry.extents) {
      auto found = highWater.find(extent.packId);
      if (found == highWater.end() || found->second < extent.endOffset) {
        highWater[extent.packId] = extent.endOffset;
      }
    }
  }
  const std::filesystem::path packs = ReportStore::Get_PackDirectory(directory);
  std::error_code ec;
  if (!std::filesystem::is_directory(packs, ec)) return true;
  for (std::filesystem::directory_iterator iterator(packs, ec), end; !ec && iterator != end;
       iterator.increment(ec)) {
    if (!iterator->is_regular_file()) continue;
    const std::string name = iterator->path().filename().u8string();
    std::uint64_t packId = 0;
    if (!ConvertFrom_PackFileName(name, packId)) continue;
    auto found = highWater.find(packId);
    if (found == highWater.end()) {
      std::error_code removeError;
      std::filesystem::remove(iterator->path(), removeError);
      if (removeError) {
        error = "cannot drop uncommitted report pack '" + name + "': " + removeError.message();
        return false;
      }
      continue;
    }
    std::error_code sizeError;
    const std::uint64_t size = std::filesystem::file_size(iterator->path(), sizeError);
    if (sizeError) continue;
    if (size > found->second) {
      std::string truncateError;
      if (!PPBPack::Truncate_Pack(iterator->path(), found->second, truncateError)) {
        error = truncateError;
        return false;
      }
    }
  }
  return true;
}

bool Test_PackFiles(const std::filesystem::path& directory) {
  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec)) return false;
  for (std::filesystem::directory_iterator iterator(directory, ec), end; !ec && iterator != end;
       iterator.increment(ec)) {
    std::uint64_t packId = 0;
    if (iterator->is_regular_file() &&
        ConvertFrom_PackFileName(iterator->path().filename().u8string(), packId)) {
      return true;
    }
  }
  return false;
}

}  // namespace

std::unique_ptr<ReportStore> ReportStore::Create_Store(const Options& options, std::string& error) {
  auto store = std::unique_ptr<ReportStore>(new ReportStore());
  store->options_ = options;
  std::error_code ec;
  std::filesystem::create_directories(Get_PackDirectory(options.directory), ec);
  if (ec) {
    error = "cannot create the report directory '" +
            ConvertTo_Utf8(options.directory) + "': " + ec.message();
    return nullptr;
  }
  PPBStoreOptions objectOptions;
  objectOptions.directory = Get_PackDirectory(options.directory);
  objectOptions.packSize = options.packSize;
  store->objects_ = PPBStore::Create_Store(objectOptions, error);
  if (!store->objects_) return nullptr;
  store->log_.open(Get_LogPath(options.directory), std::ios::binary | std::ios::app);
  if (!store->log_.is_open()) {
    error = "cannot open report log '" + ConvertTo_Utf8(Get_LogPath(options.directory)) + "'";
    return nullptr;
  }
  return store;
}

std::unique_ptr<ReportStore> ReportStore::Open_Store(const Options& options, std::string& error) {
  auto store = std::unique_ptr<ReportStore>(new ReportStore());
  store->options_ = options;
  std::error_code ec;
  std::filesystem::create_directories(Get_PackDirectory(options.directory), ec);
  if (ec) {
    error = "cannot create the report directory '" +
            ConvertTo_Utf8(options.directory) + "': " + ec.message();
    return nullptr;
  }
  const std::filesystem::path logPath = Get_LogPath(options.directory);
  std::string scanError;
  LogScanResult scan = Scan_Log(logPath, scanError);
  if (scan.fileSize != 0 && scan.validSize < scan.fileSize) {
    std::filesystem::resize_file(logPath, scan.validSize, ec);
    if (ec) {
      error = "cannot drop the truncated tail of '" + ConvertTo_Utf8(logPath) + "': " + ec.message();
      return nullptr;
    }
  }
  store->entries_ = std::move(scan.entries);
  if (!Recover_Packs(options.directory, store->entries_, error)) return nullptr;

  PPBStoreOptions objectOptions;
  objectOptions.directory = Get_PackDirectory(options.directory);
  objectOptions.packSize = options.packSize;
  objectOptions.readOnly = false;
  store->objects_ = Test_PackFiles(objectOptions.directory)
                        ? PPBStore::Open_Store(objectOptions, error)
                        : PPBStore::Create_Store(objectOptions, error);
  if (!store->objects_) return nullptr;
  store->log_.open(logPath, std::ios::binary | std::ios::app);
  if (!store->log_.is_open()) {
    error = "cannot open report log '" + ConvertTo_Utf8(logPath) + "'";
    return nullptr;
  }
  if (!store->entries_.empty()) {
    store->rootObject_ = store->entries_.back().root;
    if (!store->Load_Root(error)) return nullptr;
  }
  return store;
}

bool ReportStore::Load_Root(std::string& error) {
  std::set<ObjectId> visiting;
  std::function<bool(const ObjectId&, int, ReportNodeId&)> load =
      [&](const ObjectId& id, int depth, ReportNodeId& out) -> bool {
    if (depth > 100000) {
      error = "report tree is too deep";
      return false;
    }
    if (!visiting.insert(id).second) {
      error = "report tree contains a cycle";
      return false;
    }
    std::string payload;
    std::vector<ObjectId> refs;
    if (!objects_->Read_Object(id, payload, refs, error)) return false;
    ReportNode node;
    if (!Decode_Node(payload, node, error)) return false;
    std::vector<ReportNodeId> childIds;
    childIds.reserve(refs.size());
    for (const auto& ref : refs) {
      ReportNodeId child = kInvalidReportNode;
      if (!load(ref, depth + 1, child)) return false;
      childIds.push_back(child);
    }
    const ReportNodeId nodeId =
        tree_.Add_Restored_Node(node.name, node.title, node.content, std::move(childIds));
    ids_[nodeId] = id;
    signatures_[nodeId] = Make_Signature(node, refs);
    out = nodeId;
    visiting.erase(id);
    return true;
  };
  ReportNodeId root = kInvalidReportNode;
  if (!load(rootObject_, 0, root)) return false;
  tree_.Set_Root(root);
  return true;
}

bool ReportStore::Commit_Tree(const ReportTree& tree, const std::string& evaluatorId,
                              std::uint32_t attempt, std::string& error) {
  if (sealed_) {
    error = "report store is sealed";
    return false;
  }
  objects_->Begin_Batch();
  std::map<ReportNodeId, ObjectId> fresh;
  std::set<ReportNodeId> visiting;

  std::function<bool(ReportNodeId)> visit = [&](ReportNodeId id) -> bool {
    if (!visiting.insert(id).second) {
      error = "report tree contains a cycle";
      return false;
    }
    const std::vector<ReportNodeId> children = tree.Get_Children(id);
    std::vector<ObjectId> childObjects;
    childObjects.reserve(children.size());
    for (ReportNodeId child : children) {
      if (!visit(child)) return false;
    }
    for (ReportNodeId child : children) {
      auto found = fresh.find(child);
      if (found == fresh.end()) {
        error = "report child was not serialized";
        return false;
      }
      childObjects.push_back(found->second);
    }
    ReportNode node;
    node.name = tree.Get_Name(id);
    node.title = tree.Get_Title(id);
    node.content = tree.Get_Content(id);
    const std::string signature = Make_Signature(node, childObjects);
    auto previous = signatures_.find(id);
    auto previousId = ids_.find(id);
    if (previous != signatures_.end() && previousId != ids_.end() &&
        previous->second == signature) {
      fresh[id] = previousId->second;
      visiting.erase(id);
      return true;
    }
    const std::string payload = Encode_Node(node);
    const ObjectId written =
        objects_->Write_Object(PPBRecordType::ReportNode, payload.data(), payload.size(),
                               childObjects, error);
    if (!written.Test_Valid()) return false;
    fresh[id] = written;
    ids_[id] = written;
    signatures_[id] = signature;
    visiting.erase(id);
    return true;
  };

  if (!visit(tree.Get_Root())) return false;
  ReportLogEntry entry;
  entry.root = fresh[tree.Get_Root()];
  entry.evaluatorId = evaluatorId;
  entry.attempt = attempt;
  entry.extents = objects_->Get_BatchExtent();
  if (!Append_Entry(entry, error)) return false;
  rootObject_ = entry.root;
  return true;
}

bool ReportStore::Append_Entry(const ReportLogEntry& entry, std::string& error) {
  std::string encoded;
  Encode_Entry(encoded, entry);
  log_.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
  log_.flush();
  if (!log_) {
    error = "failed to append to report log '" + ConvertTo_Utf8(Get_LogPath(options_.directory)) + "'";
    return false;
  }
  entries_.push_back(entry);
  return true;
}

bool ReportStore::Test_Committed(const std::string& evaluatorId) const {
  for (const auto& entry : entries_) {
    if (entry.evaluatorId == evaluatorId) return true;
  }
  return false;
}

bool ReportStore::Write_Manifest(std::string& error) {
  std::string data;
  Append_U32(data, kManifestMagic);
  Append_U32(data, kFormatVersion);
  Append_U64(data, rootObject_.Get_PackId());
  Append_U64(data, rootObject_.Get_Offset());
  Append_U32(data, static_cast<std::uint32_t>(entries_.size()));
  const std::uint32_t crc = Compute_Crc32c(data.data(), data.size());
  Append_U32(data, crc);
  const std::filesystem::path path = Get_ManifestPath(options_.directory);
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream.is_open()) {
    error = "cannot write report manifest '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  stream.write(data.data(), static_cast<std::streamsize>(data.size()));
  stream.flush();
  if (!stream) {
    error = "failed to write report manifest '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  return true;
}

bool ReportStore::Seal(std::string& error) {
  if (sealed_) return true;
  if (!Write_Manifest(error)) return false;
  if (objects_ && !objects_->Seal_Store(error)) return false;
  sealed_ = true;
  return true;
}

}  // namespace postprover
