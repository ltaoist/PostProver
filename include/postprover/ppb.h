#pragma once

// PostProver Binary (PPB) object store.
//
// Parsed syntax trees are serialized exactly once and appended to immutable
// pack files.  An object is addressed by an ObjectId (pack id + byte offset)
// and never by a random number, which keeps every run deterministic.
//
// Pack layout
//   header : magic "PPBP" | version | flags | packId | maxSize | reserved
//   record : magic "PPBR" | packId | offset | type | flags | payloadSize
//            payload | referenceCount | references[] | crc32c
//   trailer: magic "PPBE" | recordCount | crc32c
//
// A pack is never allowed to grow past `maxSize`.  Logical objects larger than
// a pack are split into a small header record plus a chain of chunk records so
// that every physical record respects the limit.  Chunks may live in different
// packs.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace postprover {

std::uint32_t Compute_Crc32c(const void* data, std::size_t size);

// Monotonic pack id source.  Pack ids are never random: the coordinator owns
// them so that an identical input produces an identical pack layout.
class PackIdAllocator {
 public:
  explicit PackIdAllocator(std::uint64_t firstPackId = 1) : next_(firstPackId) {}

  std::uint64_t Allocate_PackId() { return next_.fetch_add(1, std::memory_order_relaxed); }
  std::uint64_t Peek_NextPackId() const { return next_.load(std::memory_order_relaxed); }
  void Advance_To(std::uint64_t nextPackId) {
    std::uint64_t current = next_.load(std::memory_order_relaxed);
    while (current < nextPackId &&
           !next_.compare_exchange_weak(current, nextPackId, std::memory_order_relaxed)) {
    }
  }

 private:
  std::atomic<std::uint64_t> next_;
};

namespace PPBRecordType {
constexpr std::uint16_t Blob = 1;
constexpr std::uint16_t AstNode = 2;
constexpr std::uint16_t ReportNode = 3;
}  // namespace PPBRecordType

namespace PPBRecordFlag {
constexpr std::uint16_t ChunkedHeader = 0x0001;
constexpr std::uint16_t ChunkPart = 0x0002;
}  // namespace PPBRecordFlag

class ObjectId {
 public:
  static constexpr std::uint64_t kInvalidPackId = ~static_cast<std::uint64_t>(0);

  ObjectId() = default;
  ObjectId(std::uint64_t packId, std::uint64_t offset) : packId_(packId), offset_(offset) {}

  static ObjectId New_ObjectId(std::uint64_t packId, std::uint64_t offset) {
    return ObjectId(packId, offset);
  }

  std::uint64_t Get_PackId() const { return packId_; }
  std::uint64_t Get_Offset() const { return offset_; }
  bool Test_Valid() const { return packId_ != kInvalidPackId; }

  // Base64url of the 16 byte little endian pair, without padding.
  std::string ConvertTo_String() const;
  static bool ConvertFrom_String(const std::string& text, ObjectId& out);

  bool operator==(const ObjectId& other) const {
    return packId_ == other.packId_ && offset_ == other.offset_;
  }
  bool operator!=(const ObjectId& other) const { return !(*this == other); }
  bool operator<(const ObjectId& other) const {
    return packId_ != other.packId_ ? packId_ < other.packId_ : offset_ < other.offset_;
  }

 private:
  std::uint64_t packId_ = kInvalidPackId;
  std::uint64_t offset_ = 0;
};

class PPBPack {
 public:
  struct RecordHeader {
    ObjectId id;
    std::uint16_t type = 0;
    std::uint16_t flags = 0;
    std::uint64_t payloadSize = 0;
    std::vector<ObjectId> refs;
  };

  static constexpr std::uint32_t kPackMagic = 0x50425050;    // "PPBP"
  static constexpr std::uint32_t kRecordMagic = 0x52425050;  // "PPBR"
  static constexpr std::uint32_t kTrailerMagic = 0x45425050; // "PPBE"
  static constexpr std::uint16_t kFormatVersion = 1;
  static constexpr std::uint64_t kHeaderSize = 32;
  static constexpr std::uint64_t kRecordHeaderSize = 32;
  static constexpr std::uint64_t kRecordFixedOverhead = 40;  // header + refCount + crc
  static constexpr std::uint64_t kRefSize = 16;
  static constexpr std::uint64_t kTrailerSize = 16;
  static constexpr std::uint64_t kMinPackSize = 512;

  // 40 + payload + 16 * refCount bytes.
  static std::uint64_t Get_RecordSize(std::uint64_t payloadSize, std::size_t refCount) {
    return kRecordFixedOverhead + payloadSize + kRefSize * refCount;
  }

  static std::unique_ptr<PPBPack> Create_Pack(const std::filesystem::path& path, std::uint64_t packId,
                                              std::uint64_t maxSize, std::string& error);
  static std::unique_ptr<PPBPack> Open_Pack(const std::filesystem::path& path, std::string& error);
  static bool Truncate_Pack(const std::filesystem::path& path, std::uint64_t usedSize, std::string& error);

  bool Test_Open() const { return open_; }
  std::uint64_t Get_PackId() const { return packId_; }
  std::uint64_t Get_MaxSize() const { return maxSize_; }
  std::uint64_t Get_UsedSize() const { return usedSize_; }
  std::uint64_t Get_RecordCount() const { return recordCount_; }
  bool Test_Sealed() const { return sealed_; }
  bool Test_CanFit(std::uint64_t recordSize) const {
    return !sealed_ && usedSize_ + recordSize <= maxSize_;
  }

  ObjectId Write_Record(std::uint16_t type, std::uint16_t flags, const void* data, std::uint64_t size,
                        const std::vector<ObjectId>& refs, std::string& error);
  bool Seal_Pack(std::string& error);

  bool Read_RecordHeader(const ObjectId& id, RecordHeader& out, std::string& error);
  bool Read_RecordData(const ObjectId& id, std::string& out, std::string& error);

 private:
  PPBPack() = default;

  bool Read_RecordHeaderLocked(const ObjectId& id, RecordHeader& out, std::string& error);
  bool Read_RecordDataLocked(const ObjectId& id, std::string& out, std::string& error);
  bool Read_At(std::uint64_t offset, void* buffer, std::size_t size, std::string& error);
  bool Write_At(std::uint64_t offset, const void* buffer, std::size_t size, std::string& error);

  std::filesystem::path path_;
  mutable std::fstream file_;
  mutable std::mutex mutex_;
  std::uint64_t packId_ = 0;
  std::uint64_t maxSize_ = 0;
  std::uint64_t usedSize_ = 0;
  std::uint64_t fileSize_ = 0;
  std::uint64_t recordCount_ = 0;
  bool open_ = false;
  bool writable_ = false;
  bool sealed_ = false;
};

struct PPBStoreOptions {
  std::filesystem::path directory;
  std::uint64_t packSize = 256ull * 1024ull * 1024ull;
  bool readOnly = false;
};

// Highest committed byte of one pack; used by crash recovery to truncate
// partially written records.
struct PackExtent {
  std::uint64_t packId = 0;
  std::uint64_t endOffset = 0;

  bool operator==(const PackExtent& other) const {
    return packId == other.packId && endOffset == other.endOffset;
  }
};

class PPBStore {
 public:
  static std::unique_ptr<PPBStore> Create_Store(const PPBStoreOptions& options, std::string& error);
  static std::unique_ptr<PPBStore> Open_Store(const PPBStoreOptions& options, std::string& error);

  ObjectId Write_Object(std::uint16_t type, const void* data, std::uint64_t size,
                        const std::vector<ObjectId>& refs, std::string& error);

  bool Read_Object(const ObjectId& id, std::string& data, std::string& error);
  bool Read_Object(const ObjectId& id, std::string& data, std::vector<ObjectId>& refs, std::string& error);

  // Batch bookkeeping: call Begin_Batch before writing the objects of one
  // source file, then persist the returned extents together with the commit.
  void Begin_Batch();
  std::vector<PackExtent> Get_BatchExtent() const;

  bool Seal_Store(std::string& error);

  // Drops partial records from every pack in `directory` (crash recovery for
  // stores without a commit log, such as evaluator state stores).
  static bool Recover_Packs(const std::filesystem::path& directory, std::string& error);

  std::uint64_t Get_NextPackId() const { return packIds_.Peek_NextPackId(); }
  std::uint64_t Get_PackSize() const { return options_.packSize; }
  bool Test_ReadOnly() const { return options_.readOnly; }
  const std::filesystem::path& Get_Directory() const { return options_.directory; }
  std::vector<std::uint64_t> Get_PackIds() const;

 private:
  PPBStore() = default;

  PPBPack* Open_PackById(std::uint64_t packId, std::string& error);
  PPBPack* Create_NextPack(std::string& error);
  ObjectId Write_ObjectInternal(std::uint16_t type, std::uint16_t flags, const void* data,
                                std::uint64_t size, const std::vector<ObjectId>& refs,
                                std::string& error);
  void Note_CurrentExtent();

  PPBStoreOptions options_;
  PackIdAllocator packIds_{1};
  PPBPack* current_ = nullptr;
  bool sealed_ = false;
  mutable std::mutex mutex_;
  mutable std::map<std::uint64_t, std::unique_ptr<PPBPack>> packs_;
  std::map<std::uint64_t, std::uint64_t> batchExtents_;
};

}  // namespace postprover
