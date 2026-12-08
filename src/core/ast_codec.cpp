#include "postprover/ast_codec.h"

#include <cstring>

namespace postprover {
namespace {

constexpr std::uint32_t kMaxBlobSize = 1u << 28;  // 256 MiB for a single string
constexpr std::uint32_t kMaxChildCount = 1u << 24;

void Append_U32(std::string& out, std::uint32_t value) {
  char buffer[4];
  for (int i = 0; i < 4; ++i) buffer[i] = static_cast<char>((value >> (8 * i)) & 0xFFu);
  out.append(buffer, sizeof(buffer));
}

void Append_Blob(std::string& out, const std::string& value) {
  Append_U32(out, static_cast<std::uint32_t>(value.size()));
  out.append(value);
}

std::uint32_t Get_U32(const char* in) {
  std::uint32_t value = 0;
  for (int i = 0; i < 4; ++i) {
    value |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[i])) << (8 * i);
  }
  return value;
}

class PayloadReader {
 public:
  PayloadReader(const std::string& payload) : payload_(payload) {}

  bool Read_U32(std::uint32_t& value) {
    if (payload_.size() - position_ < 4) return false;
    value = Get_U32(payload_.data() + position_);
    position_ += 4;
    return true;
  }

  bool Read_Blob(std::string& value) {
    std::uint32_t size = 0;
    if (!Read_U32(size)) return false;
    if (size > kMaxBlobSize || payload_.size() - position_ < size) return false;
    value.assign(payload_.data() + position_, size);
    position_ += size;
    return true;
  }

  bool Test_End() const { return position_ == payload_.size(); }

 private:
  const std::string& payload_;
  std::size_t position_ = 0;
};

}  // namespace

std::string AstCodec::Encode_Node(const AstNode& node, const std::vector<ObjectId>& childRefs) {
  std::string payload;
  payload.reserve(64 + node.kind.size() + node.role.size() + node.text.size() +
                  node.attributes.size() * 24);
  Append_Blob(payload, node.kind);
  Append_Blob(payload, node.role);
  Append_Blob(payload, node.text);
  Append_U32(payload, node.span.begin.offset);
  Append_U32(payload, node.span.begin.line);
  Append_U32(payload, node.span.begin.column);
  Append_U32(payload, node.span.end.offset);
  Append_U32(payload, node.span.end.line);
  Append_U32(payload, node.span.end.column);
  Append_U32(payload, static_cast<std::uint32_t>(node.attributes.size()));
  for (const auto& attribute : node.attributes) {
    Append_Blob(payload, attribute.first);
    Append_Blob(payload, attribute.second);
  }
  Append_U32(payload, static_cast<std::uint32_t>(childRefs.size()));
  return payload;
}

bool AstCodec::Decode_Node(const std::string& payload, const std::vector<ObjectId>& childRefs,
                           AstNode& node, std::string& error) {
  PayloadReader reader(payload);
  std::uint32_t attributeCount = 0;
  std::uint32_t childCount = 0;
  node = AstNode();
  if (!reader.Read_Blob(node.kind) || !reader.Read_Blob(node.role) || !reader.Read_Blob(node.text)) {
    error = "ast node payload has a truncated string field";
    return false;
  }
  if (!reader.Read_U32(node.span.begin.offset) || !reader.Read_U32(node.span.begin.line) ||
      !reader.Read_U32(node.span.begin.column) || !reader.Read_U32(node.span.end.offset) ||
      !reader.Read_U32(node.span.end.line) || !reader.Read_U32(node.span.end.column)) {
    error = "ast node payload has a truncated span";
    return false;
  }
  if (!reader.Read_U32(attributeCount) || attributeCount > kMaxBlobSize) {
    error = "ast node payload has an invalid attribute count";
    return false;
  }
  node.attributes.reserve(attributeCount);
  for (std::uint32_t i = 0; i < attributeCount; ++i) {
    std::string key;
    std::string value;
    if (!reader.Read_Blob(key) || !reader.Read_Blob(value)) {
      error = "ast node payload has a truncated attribute";
      return false;
    }
    node.attributes.emplace_back(std::move(key), std::move(value));
  }
  if (!reader.Read_U32(childCount) || childCount > kMaxChildCount) {
    error = "ast node payload has an invalid child count";
    return false;
  }
  if (childCount != childRefs.size()) {
    error = "ast node child count does not match its record references";
    return false;
  }
  if (!reader.Test_End()) {
    error = "ast node payload has trailing bytes";
    return false;
  }
  return true;
}

bool AstCodec::Prepare_Tree(const AstNode& root, PreparedTree& out, std::string& error) {
  out.nodes.clear();
  struct Frame {
    const AstNode* node = nullptr;
    std::size_t nextChild = 0;
    std::vector<std::size_t> childIndices;
  };

  std::vector<Frame> stack;
  stack.push_back(Frame{&root, 0, {}});
  while (!stack.empty()) {
    Frame& frame = stack.back();
    const AstNode& node = *frame.node;
    if (frame.nextChild < node.children.size()) {
      stack.push_back(Frame{&node.children[frame.nextChild++], 0, {}});
      continue;
    }
    if (node.kind.size() > kMaxBlobSize || node.role.size() > kMaxBlobSize ||
        node.text.size() > kMaxBlobSize) {
      error = "ast node has a string field that is too large to serialize";
      return false;
    }
    if (node.attributes.size() > kMaxBlobSize) {
      error = "ast node has too many attributes to serialize";
      return false;
    }
    for (const auto& attribute : node.attributes) {
      if (attribute.first.size() > kMaxBlobSize || attribute.second.size() > kMaxBlobSize) {
        error = "ast node attribute is too large to serialize";
        return false;
      }
    }
    if (node.children.size() > kMaxChildCount) {
      error = "ast node has too many children to serialize";
      return false;
    }

    const std::size_t index = out.nodes.size();
    PreparedNode prepared;
    const std::vector<ObjectId> placeholders(frame.childIndices.size());
    prepared.payload = Encode_Node(node, placeholders);
    prepared.children = std::move(frame.childIndices);
    out.nodes.push_back(std::move(prepared));

    stack.pop_back();
    if (stack.empty()) break;
    stack.back().childIndices.push_back(index);
  }
  return true;
}

ObjectId AstCodec::Commit_Tree(const PreparedTree& tree, PPBStore& store, std::string& error) {
  if (tree.nodes.empty()) {
    error = "prepared tree has no nodes";
    return ObjectId();
  }
  std::vector<ObjectId> ids(tree.nodes.size());
  for (std::size_t index = 0; index < tree.nodes.size(); ++index) {
    const PreparedNode& node = tree.nodes[index];
    std::vector<ObjectId> refs;
    refs.reserve(node.children.size());
    for (std::size_t child : node.children) {
      if (child >= index) {
        error = "prepared tree children must precede their parent";
        return ObjectId();
      }
      refs.push_back(ids[child]);
    }
    ids[index] =
        store.Write_Object(PPBRecordType::AstNode, node.payload.data(), node.payload.size(), refs, error);
    if (!ids[index].Test_Valid()) return ObjectId();
  }
  return ids.back();
}

ObjectId AstCodec::Write_Tree(const AstNode& root, PPBStore& store, std::string& error) {
  PreparedTree tree;
  if (!Prepare_Tree(root, tree, error)) return ObjectId();
  return Commit_Tree(tree, store, error);
}

AstNode AstCodec::Read_Tree(PPBStore& store, const ObjectId& root, std::string& error) {
  struct Frame {
    std::string payload;
    std::vector<ObjectId> refs;
    std::size_t nextChild = 0;
    std::vector<AstNode> children;
  };

  std::vector<Frame> stack;
  AstNode result;
  auto load = [&](const ObjectId& id, Frame& frame) -> bool {
    if (!store.Read_Object(id, frame.payload, frame.refs, error)) return false;
    frame.children.reserve(frame.refs.size());
    return true;
  };

  {
    Frame frame;
    if (!load(root, frame)) return AstNode();
    stack.push_back(std::move(frame));
  }

  while (!stack.empty()) {
    Frame& frame = stack.back();
    if (frame.nextChild < frame.refs.size()) {
      const ObjectId childId = frame.refs[frame.nextChild++];
      Frame child;
      if (!load(childId, child)) return AstNode();
      stack.push_back(std::move(child));
      continue;
    }
    AstNode node;
    if (!Decode_Node(frame.payload, frame.refs, node, error)) return AstNode();
    node.children = std::move(frame.children);
    stack.pop_back();
    if (stack.empty()) {
      result = std::move(node);
    } else {
      stack.back().children.push_back(std::move(node));
    }
  }
  return result;
}

}  // namespace postprover
