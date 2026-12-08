#pragma once

// Lazy, read-only view over an AST node stored in a PPB object store.
//
// Views are cheap to copy: the record of a node is decoded once and shared by
// all copies.  Evaluators should walk trees with views instead of
// materializing a full AstNode.

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "postprover/api.h"

namespace postprover {

class AstNodeView {
 public:
  AstNodeView() = default;
  AstNodeView(PPBStore* store, const ObjectId& id) : store_(store), id_(id) {}

  bool Test_Valid() const { return store_ != nullptr && id_.Test_Valid(); }
  ObjectId Get_ObjectId() const { return id_; }

  // Attempts to decode this node; false when the record is missing/corrupt.
  bool Test_Readable() const;
  const std::string& Get_LoadError() const;

  std::string Get_Kind() const;
  std::string Get_Role() const;
  std::string Get_Text() const;
  SourceSpan Get_Span() const;
  std::size_t Get_ChildCount() const;
  AstNodeView Get_Child(std::size_t index) const;

  bool Test_HasAttribute(const std::string& key) const;
  std::string Get_Attribute(const std::string& key, const std::string& fallback = {}) const;
  std::string Get_AttributeOrDefault(const std::string& key,
                                     const std::string& fallback = {}) const {
    return Get_Attribute(key, fallback);
  }

 private:
  struct Cache;

  const Cache& Get_Cache() const;

  PPBStore* store_ = nullptr;
  ObjectId id_;
  mutable std::shared_ptr<Cache> cache_;
};

}  // namespace postprover
