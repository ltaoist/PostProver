#pragma once

// Serializes a language neutral postprover::AstNode graph into PPB objects.
//
// Every node becomes one object; child objects are written first and the
// parent record stores their ObjectIds as references.  The root ObjectId is
// the only handle an evaluator needs.

#include <string>
#include <vector>

#include "postprover/api.h"
#include "postprover/ppb.h"

namespace postprover {

// A tree encoded into plain byte payloads, independent of the object store.
// Nodes are stored in post-order, so every child index is smaller than its
// parent's.  Workers can prepare trees in parallel; a single commit writer
// then assigns ObjectIds in deterministic order.
struct PreparedNode {
  std::string payload;
  std::vector<std::size_t> children;
};

struct PreparedTree {
  std::vector<PreparedNode> nodes;  // post-order; the last node is the root

  bool Test_Empty() const { return nodes.empty(); }
};

class AstCodec {
 public:
  // Writes the tree bottom-up (post-order) and returns the root object id.
  static ObjectId Write_Tree(const AstNode& root, PPBStore& store, std::string& error);

  static bool Prepare_Tree(const AstNode& root, PreparedTree& out, std::string& error);
  static ObjectId Commit_Tree(const PreparedTree& tree, PPBStore& store, std::string& error);

  // Materializes a full tree.  Used by tests and by tools that need a plain
  // AstNode; evaluators should prefer the lazy AstReader.
  static AstNode Read_Tree(PPBStore& store, const ObjectId& root, std::string& error);

  // Payload codec for a single node; child ids live in the record references.
  static std::string Encode_Node(const AstNode& node, const std::vector<ObjectId>& childRefs);
  static bool Decode_Node(const std::string& payload, const std::vector<ObjectId>& childRefs,
                          AstNode& node, std::string& error);
};

}  // namespace postprover
