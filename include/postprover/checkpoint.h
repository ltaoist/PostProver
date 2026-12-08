#pragma once

// Evaluator checkpointing.
//
// Each evaluator gets a private PPB state store plus a CheckpointControl.  The
// checkpoint only stores a state root ObjectId, a cursor and a small metadata
// string; the bulk state stays in the append-only state store.  Files are
// replaced atomically (checkpoint.bin with checkpoint.prev as fallback).

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "postprover/ppb.h"

namespace postprover {

struct CheckpointState {
  ObjectId stateRoot;
  std::uint64_t cursor = 0;
  std::string metadata;
};

class StateWriter {
 public:
  explicit StateWriter(PPBStore& store) : store_(store) {}

  PPBStore& Get_Store() { return store_; }

  ObjectId Write_Record(const void* data, std::uint64_t size, const std::vector<ObjectId>& refs,
                        std::string& error);
  ObjectId Write_Text(const std::string& text, std::string& error);

 private:
  PPBStore& store_;
};

class StateReader {
 public:
  explicit StateReader(PPBStore& store) : store_(store) {}

  PPBStore& Get_Store() { return store_; }

  bool Read_Record(const ObjectId& id, std::string& data, std::vector<ObjectId>& refs,
                   std::string& error);
  bool Read_Text(const ObjectId& id, std::string& text, std::string& error);

 private:
  PPBStore& store_;
};

class CheckpointControl {
 public:
  // Creates `directory` when needed and loads the newest valid checkpoint.
  static std::unique_ptr<CheckpointControl> Open(const std::filesystem::path& directory,
                                                 std::string& error);

  bool Test_Resumed() const { return resumed_; }
  const CheckpointState& Get_State() const { return state_; }
  bool Save_Checkpoint(const CheckpointState& state, std::string& error);

  const std::filesystem::path& Get_Directory() const { return directory_; }
  std::filesystem::path Get_CheckpointPath() const;
  std::filesystem::path Get_PreviousPath() const;

 private:
  CheckpointControl() = default;

  std::filesystem::path directory_;
  CheckpointState state_;
  bool resumed_ = false;
};

}  // namespace postprover
