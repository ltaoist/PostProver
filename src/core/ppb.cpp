#include "postprover/ppb.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <system_error>

namespace postprover {
namespace {

constexpr std::uint32_t kCrcInit = 0xFFFFFFFFu;
constexpr char kBase64UrlAlphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

const std::array<std::uint32_t, 256>& Get_CrcTable() {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> out{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t value = i;
      for (int bit = 0; bit < 8; ++bit) {
        value = (value & 1u) != 0 ? (value >> 1) ^ 0x82F63B78u : value >> 1;
      }
      out[i] = value;
    }
    return out;
  }();
  return table;
}

std::uint32_t Update_Crc32c(std::uint32_t state, const void* data, std::size_t size) {
  const std::uint32_t* table = Get_CrcTable().data();
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  for (std::size_t i = 0; i < size; ++i) {
    state = table[(state ^ bytes[i]) & 0xFFu] ^ (state >> 8);
  }
  return state;
}

std::string ConvertTo_Utf8(const std::filesystem::path& path) { return path.u8string(); }

void Write_Le16(char* out, std::uint16_t value) {
  out[0] = static_cast<char>(value & 0xFFu);
  out[1] = static_cast<char>((value >> 8) & 0xFFu);
}

void Write_Le32(char* out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) out[i] = static_cast<char>((value >> (8 * i)) & 0xFFu);
}

void Write_Le64(char* out, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) out[i] = static_cast<char>((value >> (8 * i)) & 0xFFu);
}

std::uint16_t Read_Le16(const char* in) {
  return static_cast<std::uint16_t>(static_cast<unsigned char>(in[0]) |
                                    (static_cast<unsigned char>(in[1]) << 8));
}

std::uint32_t Read_Le32(const char* in) {
  std::uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    value |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[i])) << (8 * i);
  }
  return value;
}

std::uint64_t Read_Le64(const char* in) {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) {
    value |= static_cast<std::uint64_t>(static_cast<unsigned char>(in[i])) << (8 * i);
  }
  return value;
}

void Append_U32(std::string& out, std::uint32_t value) {
  char buffer[4];
  Write_Le32(buffer, value);
  out.append(buffer, sizeof(buffer));
}

void Append_U64(std::string& out, std::uint64_t value) {
  char buffer[8];
  Write_Le64(buffer, value);
  out.append(buffer, sizeof(buffer));
}

std::string Encode_Base64Url(const unsigned char* data, std::size_t size) {
  std::string out;
  out.reserve((size * 4 + 2) / 3);
  std::size_t i = 0;
  while (i + 3 <= size) {
    const std::uint32_t value = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                static_cast<std::uint32_t>(data[i + 2]);
    out.push_back(kBase64UrlAlphabet[(value >> 18) & 0x3F]);
    out.push_back(kBase64UrlAlphabet[(value >> 12) & 0x3F]);
    out.push_back(kBase64UrlAlphabet[(value >> 6) & 0x3F]);
    out.push_back(kBase64UrlAlphabet[value & 0x3F]);
    i += 3;
  }
  if (i + 1 == size) {
    const std::uint32_t value = static_cast<std::uint32_t>(data[i]) << 16;
    out.push_back(kBase64UrlAlphabet[(value >> 18) & 0x3F]);
    out.push_back(kBase64UrlAlphabet[(value >> 12) & 0x3F]);
  } else if (i + 2 == size) {
    const std::uint32_t value = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (static_cast<std::uint32_t>(data[i + 1]) << 8);
    out.push_back(kBase64UrlAlphabet[(value >> 18) & 0x3F]);
    out.push_back(kBase64UrlAlphabet[(value >> 12) & 0x3F]);
    out.push_back(kBase64UrlAlphabet[(value >> 6) & 0x3F]);
  }
  return out;
}

int ConvertFrom_Base64UrlChar(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '-') return 62;
  if (c == '_') return 63;
  return -1;
}

bool Decode_Base64Url(const std::string& text, std::string& out) {
  out.clear();
  std::uint32_t accumulator = 0;
  int bits = 0;
  for (char c : text) {
    if (c == '=') break;
    const int value = ConvertFrom_Base64UrlChar(c);
    if (value < 0) return false;
    accumulator = (accumulator << 6) | static_cast<std::uint32_t>(value);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((accumulator >> bits) & 0xFFu));
    }
  }
  return true;
}

std::string Format_PackFileName(std::uint64_t packId) {
  std::string digits = std::to_string(packId);
  if (digits.size() < 12) digits.insert(0, 12 - digits.size(), '0');
  return "p-" + digits + ".ppb";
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

std::uint32_t Compute_Crc32c(const void* data, std::size_t size) {
  return ~Update_Crc32c(kCrcInit, data, size);
}

// ---------------------------------------------------------------------------
// ObjectId
// ---------------------------------------------------------------------------

std::string ObjectId::ConvertTo_String() const {
  unsigned char bytes[16];
  Write_Le64(reinterpret_cast<char*>(bytes), packId_);
  Write_Le64(reinterpret_cast<char*>(bytes + 8), offset_);
  return Encode_Base64Url(bytes, sizeof(bytes));
}

bool ObjectId::ConvertFrom_String(const std::string& text, ObjectId& out) {
  std::string bytes;
  if (!Decode_Base64Url(text, bytes) || bytes.size() != 16) return false;
  out = ObjectId(Read_Le64(bytes.data()), Read_Le64(bytes.data() + 8));
  return true;
}

// ---------------------------------------------------------------------------
// PPBPack
// ---------------------------------------------------------------------------

std::unique_ptr<PPBPack> PPBPack::Create_Pack(const std::filesystem::path& path, std::uint64_t packId,
                                              std::uint64_t maxSize, std::string& error) {
  if (maxSize < kMinPackSize) {
    error = "pack size " + std::to_string(maxSize) + " is below the minimum of " +
            std::to_string(kMinPackSize);
    return nullptr;
  }
  auto pack = std::unique_ptr<PPBPack>(new PPBPack());
  pack->path_ = path;
  pack->packId_ = packId;
  pack->maxSize_ = maxSize;
  pack->writable_ = true;
  pack->file_.open(path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
  if (!pack->file_.is_open()) {
    error = "cannot create pack '" + ConvertTo_Utf8(path) + "'";
    return nullptr;
  }
  char header[kHeaderSize] = {};
  Write_Le32(header, kPackMagic);
  Write_Le16(header + 4, kFormatVersion);
  Write_Le16(header + 6, 0);
  Write_Le64(header + 8, packId);
  Write_Le64(header + 16, maxSize);
  Write_Le64(header + 24, 0);
  if (!pack->Write_At(0, header, sizeof(header), error)) return nullptr;
  pack->usedSize_ = kHeaderSize;
  pack->fileSize_ = kHeaderSize;
  pack->open_ = true;
  return pack;
}

std::unique_ptr<PPBPack> PPBPack::Open_Pack(const std::filesystem::path& path, std::string& error) {
  auto pack = std::unique_ptr<PPBPack>(new PPBPack());
  pack->path_ = path;
  pack->file_.open(path, std::ios::binary | std::ios::in);
  if (!pack->file_.is_open()) {
    error = "cannot open pack '" + ConvertTo_Utf8(path) + "'";
    return nullptr;
  }
  pack->file_.seekg(0, std::ios::end);
  const std::streamoff end = pack->file_.tellg();
  if (end < static_cast<std::streamoff>(kHeaderSize)) {
    error = "pack '" + ConvertTo_Utf8(path) + "' is truncated";
    return nullptr;
  }
  pack->fileSize_ = static_cast<std::uint64_t>(end);
  char header[kHeaderSize] = {};
  pack->file_.seekg(0, std::ios::beg);
  pack->file_.read(header, static_cast<std::streamsize>(sizeof(header)));
  if (pack->file_.gcount() != static_cast<std::streamsize>(sizeof(header))) {
    error = "pack '" + ConvertTo_Utf8(path) + "' is truncated";
    return nullptr;
  }
  if (Read_Le32(header) != kPackMagic) {
    error = "pack '" + ConvertTo_Utf8(path) + "' has an invalid magic";
    return nullptr;
  }
  const std::uint16_t version = Read_Le16(header + 4);
  if (version != kFormatVersion) {
    error = "pack '" + ConvertTo_Utf8(path) + "' uses format version " + std::to_string(version) +
            ", expected " + std::to_string(kFormatVersion);
    return nullptr;
  }
  pack->packId_ = Read_Le64(header + 8);
  pack->maxSize_ = Read_Le64(header + 16);
  pack->usedSize_ = pack->fileSize_;
  pack->open_ = true;
  return pack;
}

bool PPBPack::Truncate_Pack(const std::filesystem::path& path, std::uint64_t usedSize,
                            std::string& error) {
  if (usedSize < kHeaderSize) {
    error = "cannot truncate pack '" + ConvertTo_Utf8(path) + "' below its header";
    return false;
  }
  std::error_code ec;
  std::filesystem::resize_file(path, usedSize, ec);
  if (ec) {
    error = "cannot truncate pack '" + ConvertTo_Utf8(path) + "': " + ec.message();
    return false;
  }
  return true;
}

bool PPBPack::Write_At(std::uint64_t offset, const void* buffer, std::size_t size, std::string& error) {
  file_.clear();
  file_.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
  file_.write(static_cast<const char*>(buffer), static_cast<std::streamsize>(size));
  if (!file_) {
    error = "failed to write pack '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  return true;
}

bool PPBPack::Read_At(std::uint64_t offset, void* buffer, std::size_t size, std::string& error) {
  if (offset > fileSize_ || size > fileSize_ - offset) {
    error = "read of " + std::to_string(size) + " bytes at offset " + std::to_string(offset) +
            " is outside pack '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  file_.clear();
  file_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
  file_.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size));
  if (file_.gcount() != static_cast<std::streamsize>(size)) {
    error = "short read from pack '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  return true;
}

ObjectId PPBPack::Write_Record(std::uint16_t type, std::uint16_t flags, const void* data,
                               std::uint64_t size, const std::vector<ObjectId>& refs,
                               std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!open_ || !writable_) {
    error = "pack '" + ConvertTo_Utf8(path_) + "' is not writable";
    return ObjectId();
  }
  if (sealed_) {
    error = "pack '" + ConvertTo_Utf8(path_) + "' is sealed";
    return ObjectId();
  }
  if (size != 0 && data == nullptr) {
    error = "cannot write a null payload";
    return ObjectId();
  }
  if (refs.size() > static_cast<std::size_t>(~static_cast<std::uint32_t>(0))) {
    error = "too many references for one record";
    return ObjectId();
  }
  const std::uint64_t recordSize = Get_RecordSize(size, refs.size());
  if (usedSize_ + recordSize > maxSize_) {
    error = "record of " + std::to_string(recordSize) + " bytes does not fit into pack '" +
            ConvertTo_Utf8(path_) + "' (" + std::to_string(usedSize_) + " of " +
            std::to_string(maxSize_) + " bytes used)";
    return ObjectId();
  }

  const std::uint64_t offset = usedSize_;
  char header[kRecordHeaderSize] = {};
  Write_Le32(header, kRecordMagic);
  Write_Le64(header + 4, packId_);
  Write_Le64(header + 12, offset);
  Write_Le16(header + 20, type);
  Write_Le16(header + 22, flags);
  Write_Le64(header + 24, size);

  std::uint32_t crc = kCrcInit;
  crc = Update_Crc32c(crc, header, sizeof(header));
  if (size != 0) crc = Update_Crc32c(crc, data, static_cast<std::size_t>(size));
  std::string refBlock;
  refBlock.reserve(4 + refs.size() * kRefSize);
  Append_U32(refBlock, static_cast<std::uint32_t>(refs.size()));
  for (const auto& ref : refs) {
    Append_U64(refBlock, ref.Get_PackId());
    Append_U64(refBlock, ref.Get_Offset());
  }
  crc = Update_Crc32c(crc, refBlock.data(), refBlock.size());
  const std::uint32_t finalCrc = ~crc;

  std::uint64_t cursor = offset;
  if (!Write_At(cursor, header, sizeof(header), error)) return ObjectId();
  cursor += sizeof(header);
  if (size != 0) {
    if (!Write_At(cursor, data, static_cast<std::size_t>(size), error)) return ObjectId();
    cursor += size;
  }
  if (!Write_At(cursor, refBlock.data(), refBlock.size(), error)) return ObjectId();
  cursor += refBlock.size();
  char crcBytes[4];
  Write_Le32(crcBytes, finalCrc);
  if (!Write_At(cursor, crcBytes, sizeof(crcBytes), error)) return ObjectId();
  cursor += sizeof(crcBytes);

  usedSize_ = cursor;
  fileSize_ = std::max(fileSize_, usedSize_);
  ++recordCount_;
  return ObjectId(packId_, offset);
}

bool PPBPack::Seal_Pack(std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!open_) {
    error = "pack '" + ConvertTo_Utf8(path_) + "' is not open";
    return false;
  }
  if (sealed_) return true;
  if (usedSize_ + kTrailerSize <= maxSize_) {
    char trailer[kTrailerSize] = {};
    Write_Le32(trailer, kTrailerMagic);
    Write_Le64(trailer + 4, recordCount_);
    const std::uint32_t crc = Compute_Crc32c(trailer + 4, 8);
    Write_Le32(trailer + 12, crc);
    if (!Write_At(usedSize_, trailer, sizeof(trailer), error)) return false;
    usedSize_ += kTrailerSize;
    fileSize_ = std::max(fileSize_, usedSize_);
  }
  file_.flush();
  if (!file_) {
    error = "failed to flush pack '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  sealed_ = true;
  return true;
}

bool PPBPack::Read_RecordHeader(const ObjectId& id, RecordHeader& out, std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  return Read_RecordHeaderLocked(id, out, error);
}

bool PPBPack::Read_RecordHeaderLocked(const ObjectId& id, RecordHeader& out, std::string& error) {
  if (!open_) {
    error = "pack '" + ConvertTo_Utf8(path_) + "' is not open";
    return false;
  }
  if (id.Get_PackId() != packId_) {
    error = "object id does not belong to pack " + std::to_string(packId_);
    return false;
  }
  const std::uint64_t offset = id.Get_Offset();
  char header[kRecordHeaderSize] = {};
  if (!Read_At(offset, header, sizeof(header), error)) return false;
  if (Read_Le32(header) != kRecordMagic) {
    error = "record at offset " + std::to_string(offset) + " of pack '" + ConvertTo_Utf8(path_) +
            "' has an invalid magic";
    return false;
  }
  if (Read_Le64(header + 4) != packId_ || Read_Le64(header + 12) != offset) {
    error = "record header at offset " + std::to_string(offset) + " of pack '" +
            ConvertTo_Utf8(path_) + "' is inconsistent";
    return false;
  }
  out.id = ObjectId(packId_, offset);
  out.type = Read_Le16(header + 20);
  out.flags = Read_Le16(header + 22);
  out.payloadSize = Read_Le64(header + 24);
  if (out.payloadSize > fileSize_) {
    error = "record at offset " + std::to_string(offset) + " of pack '" + ConvertTo_Utf8(path_) +
            "' declares an oversized payload";
    return false;
  }
  const std::uint64_t refStart = offset + kRecordHeaderSize + out.payloadSize;
  if (refStart > fileSize_ || fileSize_ - refStart < 4) {
    error = "record at offset " + std::to_string(offset) + " of pack '" + ConvertTo_Utf8(path_) +
            "' is truncated";
    return false;
  }
  char countBytes[4] = {};
  if (!Read_At(refStart, countBytes, sizeof(countBytes), error)) return false;
  const std::uint32_t refCount = Read_Le32(countBytes);
  const std::uint64_t refsBytes = static_cast<std::uint64_t>(refCount) * kRefSize;
  const std::uint64_t refEnd = refStart + 4 + refsBytes + 4;
  if (refCount > fileSize_ / kRefSize || refEnd > fileSize_) {
    error = "record at offset " + std::to_string(offset) + " of pack '" + ConvertTo_Utf8(path_) +
            "' has an invalid reference count";
    return false;
  }
  std::string refBuffer(static_cast<std::size_t>(refsBytes), '\0');
  if (!refBuffer.empty() && !Read_At(refStart + 4, refBuffer.data(), refBuffer.size(), error)) {
    return false;
  }
  out.refs.clear();
  out.refs.reserve(refCount);
  for (std::uint32_t i = 0; i < refCount; ++i) {
    const char* entry = refBuffer.data() + static_cast<std::size_t>(i) * kRefSize;
    out.refs.push_back(ObjectId(Read_Le64(entry), Read_Le64(entry + 8)));
  }
  return true;
}

bool PPBPack::Read_RecordData(const ObjectId& id, std::string& out, std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  return Read_RecordDataLocked(id, out, error);
}

bool PPBPack::Read_RecordDataLocked(const ObjectId& id, std::string& out, std::string& error) {
  RecordHeader header;
  if (!Read_RecordHeaderLocked(id, header, error)) return false;
  const std::uint64_t total =
      kRecordHeaderSize + header.payloadSize + 4 + kRefSize * header.refs.size() + 4;
  std::string record(static_cast<std::size_t>(total), '\0');
  if (!Read_At(id.Get_Offset(), record.data(), record.size(), error)) return false;
  const std::uint32_t storedCrc =
      Read_Le32(record.data() + record.size() - 4);
  const std::uint32_t actualCrc = Compute_Crc32c(record.data(), record.size() - 4);
  if (storedCrc != actualCrc) {
    error = "checksum mismatch for record at offset " + std::to_string(id.Get_Offset()) +
            " of pack '" + ConvertTo_Utf8(path_) + "'";
    return false;
  }
  out.assign(record.data() + kRecordHeaderSize, static_cast<std::size_t>(header.payloadSize));
  return true;
}

// ---------------------------------------------------------------------------
// PPBStore
// ---------------------------------------------------------------------------

std::vector<std::uint64_t> PPBStore::Get_PackIds() const {
  std::vector<std::uint64_t> ids;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(options_.directory, ec)) {
    if (ec) break;
    if (!entry.is_regular_file()) continue;
    std::uint64_t packId = 0;
    if (ConvertFrom_PackFileName(entry.path().filename().string(), packId)) ids.push_back(packId);
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

std::unique_ptr<PPBStore> PPBStore::Create_Store(const PPBStoreOptions& options, std::string& error) {
  if (options.readOnly) {
    error = "Create_Store cannot be used in read-only mode";
    return nullptr;
  }
  if (options.directory.empty()) {
    error = "store directory is empty";
    return nullptr;
  }
  if (options.packSize < PPBPack::kMinPackSize) {
    error = "pack size " + std::to_string(options.packSize) + " is below the minimum of " +
            std::to_string(PPBPack::kMinPackSize);
    return nullptr;
  }
  std::error_code ec;
  std::filesystem::create_directories(options.directory, ec);
  if (ec) {
    error = "cannot create store directory '" + ConvertTo_Utf8(options.directory) + "': " + ec.message();
    return nullptr;
  }
  auto store = std::unique_ptr<PPBStore>(new PPBStore());
  store->options_ = options;
  std::uint64_t nextPackId = 1;
  for (std::uint64_t packId : store->Get_PackIds()) {
    nextPackId = std::max(nextPackId, packId + 1);
  }
  store->packIds_.Advance_To(nextPackId);
  return store;
}

std::unique_ptr<PPBStore> PPBStore::Open_Store(const PPBStoreOptions& options, std::string& error) {
  if (options.directory.empty()) {
    error = "store directory is empty";
    return nullptr;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(options.directory, ec)) {
    error = "store directory '" + ConvertTo_Utf8(options.directory) + "' does not exist";
    return nullptr;
  }
  auto store = std::unique_ptr<PPBStore>(new PPBStore());
  store->options_ = options;
  std::uint64_t nextPackId = 1;
  for (std::uint64_t packId : store->Get_PackIds()) {
    nextPackId = std::max(nextPackId, packId + 1);
  }
  store->packIds_.Advance_To(nextPackId);
  return store;
}

PPBPack* PPBStore::Open_PackById(std::uint64_t packId, std::string& error) {
  auto found = packs_.find(packId);
  if (found != packs_.end()) return found->second.get();
  const std::filesystem::path path = options_.directory / Format_PackFileName(packId);
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    error = "pack " + std::to_string(packId) + " does not exist in '" +
            ConvertTo_Utf8(options_.directory) + "'";
    return nullptr;
  }
  auto pack = PPBPack::Open_Pack(path, error);
  if (!pack) return nullptr;
  PPBPack* raw = pack.get();
  packs_.emplace(packId, std::move(pack));
  return raw;
}

PPBPack* PPBStore::Create_NextPack(std::string& error) {
  const std::uint64_t packId = packIds_.Allocate_PackId();
  const std::filesystem::path path = options_.directory / Format_PackFileName(packId);
  auto pack = PPBPack::Create_Pack(path, packId, options_.packSize, error);
  if (!pack) return nullptr;
  PPBPack* raw = pack.get();
  packs_.emplace(packId, std::move(pack));
  current_ = raw;
  return raw;
}

ObjectId PPBStore::Write_Object(std::uint16_t type, const void* data, std::uint64_t size,
                                const std::vector<ObjectId>& refs, std::string& error) {
  return Write_ObjectInternal(type, 0, data, size, refs, error);
}

ObjectId PPBStore::Write_ObjectInternal(std::uint16_t type, std::uint16_t flags, const void* data,
                                        std::uint64_t size, const std::vector<ObjectId>& refs,
                                        std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (options_.readOnly) {
    error = "store '" + ConvertTo_Utf8(options_.directory) + "' is read-only";
    return ObjectId();
  }
  if (sealed_) {
    error = "store '" + ConvertTo_Utf8(options_.directory) + "' is sealed";
    return ObjectId();
  }
  if (size != 0 && data == nullptr) {
    error = "cannot write a null payload";
    return ObjectId();
  }
  if (refs.size() > static_cast<std::size_t>(~static_cast<std::uint32_t>(0))) {
    error = "too many references for one object";
    return ObjectId();
  }

  const std::uint64_t recordSize = PPBPack::Get_RecordSize(size, refs.size());
  if (PPBPack::kHeaderSize + recordSize <= options_.packSize) {
    if (current_ == nullptr || !current_->Test_CanFit(recordSize)) {
      if (Create_NextPack(error) == nullptr) return ObjectId();
    }
    const ObjectId id = current_->Write_Record(type, flags, data, size, refs, error);
    if (id.Test_Valid()) Note_CurrentExtent();
    return id;
  }

  const std::uint64_t chunkPayload =
      options_.packSize - PPBPack::kHeaderSize - PPBPack::Get_RecordSize(0, 1);
  if (chunkPayload == 0) {
    error = "pack size " + std::to_string(options_.packSize) + " is too small for chunked objects";
    return ObjectId();
  }
  const std::uint64_t chunkCount = size / chunkPayload + (size % chunkPayload != 0 ? 1 : 0);
  ObjectId next;
  for (std::uint64_t index = chunkCount; index-- > 0;) {
    const std::uint64_t start = index * chunkPayload;
    const std::uint64_t length = std::min(chunkPayload, size - start);
    std::vector<ObjectId> chunkRefs;
    if (next.Test_Valid()) chunkRefs.push_back(next);
    const std::uint64_t need = PPBPack::Get_RecordSize(length, chunkRefs.size());
    if (current_ == nullptr || !current_->Test_CanFit(need)) {
      if (Create_NextPack(error) == nullptr) return ObjectId();
    }
    const char* bytes = static_cast<const char*>(data) + start;
    next = current_->Write_Record(type, PPBRecordFlag::ChunkPart, bytes, length, chunkRefs, error);
    if (!next.Test_Valid()) return ObjectId();
    Note_CurrentExtent();
  }

  std::string headerPayload;
  headerPayload.reserve(12 + refs.size() * PPBPack::kRefSize);
  Append_U64(headerPayload, size);
  Append_U32(headerPayload, static_cast<std::uint32_t>(refs.size()));
  for (const auto& ref : refs) {
    Append_U64(headerPayload, ref.Get_PackId());
    Append_U64(headerPayload, ref.Get_Offset());
  }
  const std::uint64_t headerNeed = PPBPack::Get_RecordSize(headerPayload.size(), 1);
  if (current_ == nullptr || !current_->Test_CanFit(headerNeed)) {
    if (Create_NextPack(error) == nullptr) return ObjectId();
  }
  const ObjectId headerId = current_->Write_Record(
      type, PPBRecordFlag::ChunkedHeader, headerPayload.data(), headerPayload.size(), {next}, error);
  if (headerId.Test_Valid()) Note_CurrentExtent();
  return headerId;
}

void PPBStore::Note_CurrentExtent() {
  if (current_ == nullptr) return;
  std::uint64_t& end = batchExtents_[current_->Get_PackId()];
  end = std::max(end, current_->Get_UsedSize());
}

void PPBStore::Begin_Batch() {
  std::lock_guard<std::mutex> lock(mutex_);
  batchExtents_.clear();
}

std::vector<PackExtent> PPBStore::Get_BatchExtent() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<PackExtent> extents;
  extents.reserve(batchExtents_.size());
  for (const auto& item : batchExtents_) extents.push_back(PackExtent{item.first, item.second});
  return extents;
}

bool PPBStore::Read_Object(const ObjectId& id, std::string& data, std::string& error) {
  std::vector<ObjectId> refs;
  return Read_Object(id, data, refs, error);
}

bool PPBStore::Read_Object(const ObjectId& id, std::string& data, std::vector<ObjectId>& refs,
                           std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!id.Test_Valid()) {
    error = "cannot read an invalid object id";
    return false;
  }
  PPBPack* pack = Open_PackById(id.Get_PackId(), error);
  if (pack == nullptr) return false;
  PPBPack::RecordHeader header;
  if (!pack->Read_RecordHeader(id, header, error)) return false;

  if ((header.flags & PPBRecordFlag::ChunkedHeader) == 0) {
    if ((header.flags & PPBRecordFlag::ChunkPart) != 0) {
      error = "object id refers to a chunk record instead of a chunked header";
      return false;
    }
    if (!pack->Read_RecordData(id, data, error)) return false;
    refs = header.refs;
    return true;
  }

  std::string headerPayload;
  if (!pack->Read_RecordData(id, headerPayload, error)) return false;
  if (headerPayload.size() < 12) {
    error = "chunked object header is truncated";
    return false;
  }
  const std::uint64_t totalLength = Read_Le64(headerPayload.data());
  const std::uint32_t logicalRefCount = Read_Le32(headerPayload.data() + 8);
  if (headerPayload.size() != 12 + static_cast<std::uint64_t>(logicalRefCount) * PPBPack::kRefSize) {
    error = "chunked object header has an inconsistent reference count";
    return false;
  }
  refs.clear();
  refs.reserve(logicalRefCount);
  for (std::uint32_t i = 0; i < logicalRefCount; ++i) {
    const char* entry = headerPayload.data() + 12 + static_cast<std::size_t>(i) * PPBPack::kRefSize;
    refs.push_back(ObjectId(Read_Le64(entry), Read_Le64(entry + 8)));
  }
  if (header.refs.size() != 1) {
    error = "chunked object header must reference exactly one chunk";
    return false;
  }

  std::string out;
  out.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(totalLength, 1ull << 24)));
  ObjectId cursor = header.refs.front();
  std::uint64_t guard = 0;
  while (out.size() < totalLength) {
    if (!cursor.Test_Valid()) {
      error = "chunk chain ended before the object was complete";
      return false;
    }
    if (++guard > totalLength + 1) {
      error = "chunk chain does not terminate";
      return false;
    }
    PPBPack* chunkPack = Open_PackById(cursor.Get_PackId(), error);
    if (chunkPack == nullptr) return false;
    PPBPack::RecordHeader chunk;
    if (!chunkPack->Read_RecordHeader(cursor, chunk, error)) return false;
    if ((chunk.flags & PPBRecordFlag::ChunkPart) == 0) {
      error = "chunk chain references a non-chunk record";
      return false;
    }
    std::string chunkData;
    if (!chunkPack->Read_RecordData(cursor, chunkData, error)) return false;
    if (chunkData.size() > totalLength - out.size()) {
      error = "chunk chain overflows the declared object length";
      return false;
    }
    out += chunkData;
    cursor = chunk.refs.empty() ? ObjectId() : chunk.refs.front();
  }
  data = std::move(out);
  return true;
}

bool PPBStore::Seal_Store(std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (sealed_) return true;
  if (current_ != nullptr && !current_->Seal_Pack(error)) return false;
  sealed_ = true;
  return true;
}

bool PPBStore::Recover_Packs(const std::filesystem::path& directory, std::string& error) {
  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec)) return true;
  std::vector<std::pair<std::filesystem::path, std::uint64_t>> truncations;
  for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
    if (ec) break;
    if (!entry.is_regular_file()) continue;
    std::uint64_t filePackId = 0;
    if (!ConvertFrom_PackFileName(entry.path().filename().string(), filePackId)) continue;

    auto pack = PPBPack::Open_Pack(entry.path(), error);
    if (!pack) return false;
    const std::uint64_t packId = pack->Get_PackId();
    const std::uint64_t fileSize = pack->Get_UsedSize();
    std::uint64_t offset = PPBPack::kHeaderSize;
    while (offset + PPBPack::kRecordHeaderSize <= fileSize) {
      PPBPack::RecordHeader header;
      std::string recordError;
      if (!pack->Read_RecordHeader(ObjectId(packId, offset), header, recordError)) {
        error.clear();
        break;
      }
      std::string payload;
      if (!pack->Read_RecordData(ObjectId(packId, offset), payload, recordError)) {
        error.clear();
        break;
      }
      offset += PPBPack::Get_RecordSize(header.payloadSize, header.refs.size());
    }
    if (offset < fileSize) truncations.emplace_back(entry.path(), offset);
    pack.reset();
  }
  if (ec) {
    error = "cannot scan pack directory '" + ConvertTo_Utf8(directory) + "': " + ec.message();
    return false;
  }
  for (const auto& truncation : truncations) {
    if (!PPBPack::Truncate_Pack(truncation.first, truncation.second, error)) return false;
  }
  return true;
}

}  // namespace postprover
