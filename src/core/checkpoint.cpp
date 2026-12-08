#include "postprover/checkpoint.h"

#include <fstream>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdio>
#endif

namespace postprover {
namespace {

constexpr std::uint32_t kCheckpointMagic = 0x4B435050;  // "PPCK"
constexpr std::uint32_t kFormatVersion = 1;
constexpr std::uint32_t kMaxMetadataSize = 1u << 20;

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

bool Replace_File(const std::filesystem::path& from, const std::filesystem::path& to,
                  std::string& error) {
#if defined(_WIN32)
  if (MoveFileExW(from.wstring().c_str(), to.wstring().c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
    error = "cannot replace '" + ConvertTo_Utf8(to) + "' (error " +
            std::to_string(static_cast<unsigned long>(GetLastError())) + ")";
    return false;
  }
  return true;
#else
  if (std::rename(from.u8string().c_str(), to.u8string().c_str()) != 0) {
    error = "cannot replace '" + ConvertTo_Utf8(to) + "'";
    return false;
  }
  return true;
#endif
}

bool Decode_Checkpoint(const std::string& data, CheckpointState& state, std::string& error) {
  if (data.size() < 40) {
    error = "checkpoint is truncated";
    return false;
  }
  const std::uint32_t storedCrc = Get_U32(data.data() + data.size() - 4);
  const std::uint32_t actualCrc = Compute_Crc32c(data.data(), data.size() - 4);
  if (storedCrc != actualCrc) {
    error = "checkpoint failed its checksum";
    return false;
  }
  if (Get_U32(data.data()) != kCheckpointMagic || Get_U32(data.data() + 4) != kFormatVersion) {
    error = "checkpoint has an invalid header";
    return false;
  }
  state.stateRoot = ObjectId::New_ObjectId(Get_U64(data.data() + 8), Get_U64(data.data() + 16));
  state.cursor = Get_U64(data.data() + 24);
  const std::uint32_t metadataSize = Get_U32(data.data() + 32);
  if (metadataSize > kMaxMetadataSize || data.size() != 40ull + metadataSize) {
    error = "checkpoint has an invalid metadata size";
    return false;
  }
  state.metadata.assign(data.data() + 36, metadataSize);
  return true;
}

bool Read_CheckpointFile(const std::filesystem::path& path, CheckpointState& state,
                         std::string& error) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    error = "cannot open checkpoint '" + ConvertTo_Utf8(path) + "'";
    return false;
  }
  std::string data((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  return Decode_Checkpoint(data, state, error);
}

}  // namespace

std::filesystem::path CheckpointControl::Get_CheckpointPath() const {
  return directory_ / "checkpoint.bin";
}

std::filesystem::path CheckpointControl::Get_PreviousPath() const {
  return directory_ / "checkpoint.prev";
}

ObjectId StateWriter::Write_Record(const void* data, std::uint64_t size,
                                   const std::vector<ObjectId>& refs, std::string& error) {
  return store_.Write_Object(PPBRecordType::Blob, data, size, refs, error);
}

ObjectId StateWriter::Write_Text(const std::string& text, std::string& error) {
  return Write_Record(text.data(), text.size(), {}, error);
}

bool StateReader::Read_Record(const ObjectId& id, std::string& data,
                              std::vector<ObjectId>& refs, std::string& error) {
  return store_.Read_Object(id, data, refs, error);
}

bool StateReader::Read_Text(const ObjectId& id, std::string& text, std::string& error) {
  std::vector<ObjectId> refs;
  return store_.Read_Object(id, text, refs, error);
}

std::unique_ptr<CheckpointControl> CheckpointControl::Open(
    const std::filesystem::path& directory, std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  if (ec) {
    error = "cannot create checkpoint directory '" + ConvertTo_Utf8(directory) + "': " + ec.message();
    return nullptr;
  }
  auto control = std::unique_ptr<CheckpointControl>(new CheckpointControl());
  control->directory_ = directory;
  std::string currentError;
  if (Read_CheckpointFile(control->Get_CheckpointPath(), control->state_, currentError)) {
    control->resumed_ = true;
    return control;
  }
  std::string previousError;
  if (Read_CheckpointFile(control->Get_PreviousPath(), control->state_, previousError)) {
    control->resumed_ = true;
  }
  return control;
}

bool CheckpointControl::Save_Checkpoint(const CheckpointState& state, std::string& error) {
  std::string data;
  data.reserve(40 + state.metadata.size());
  Append_U32(data, kCheckpointMagic);
  Append_U32(data, kFormatVersion);
  Append_U64(data, state.stateRoot.Get_PackId());
  Append_U64(data, state.stateRoot.Get_Offset());
  Append_U64(data, state.cursor);
  Append_U32(data, static_cast<std::uint32_t>(state.metadata.size()));
  data.append(state.metadata);
  Append_U32(data, Compute_Crc32c(data.data(), data.size()));

  const std::filesystem::path temporary = directory_ / "checkpoint.tmp";
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
      error = "cannot write checkpoint '" + ConvertTo_Utf8(temporary) + "'";
      return false;
    }
    stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    stream.flush();
    if (!stream) {
      error = "failed while writing checkpoint '" + ConvertTo_Utf8(temporary) + "'";
      return false;
    }
  }

  std::error_code ec;
  if (std::filesystem::exists(Get_CheckpointPath(), ec) &&
      !Replace_File(Get_CheckpointPath(), Get_PreviousPath(), error)) {
    return false;
  }
  if (!Replace_File(temporary, Get_CheckpointPath(), error)) return false;
  state_ = state;
  resumed_ = true;
  return true;
}

}  // namespace postprover
