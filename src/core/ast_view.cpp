#include "postprover/ast_view.h"

#include <utility>

#include "postprover/ast_codec.h"

namespace postprover {

struct AstNodeView::Cache {
  bool loaded = false;
  bool failed = false;
  std::string error;
  AstNode node;
  std::vector<ObjectId> children;
};

const AstNodeView::Cache& AstNodeView::Get_Cache() const {
  if (cache_) return *cache_;
  cache_ = std::make_shared<Cache>();
  Cache& cache = *cache_;
  if (!Test_Valid()) {
    cache.failed = true;
    cache.error = "ast node view is not addressable";
    return cache;
  }
  std::string payload;
  std::vector<ObjectId> refs;
  if (!store_->Read_Object(id_, payload, refs, cache.error)) {
    cache.failed = true;
    return cache;
  }
  if (!AstCodec::Decode_Node(payload, refs, cache.node, cache.error)) {
    cache.failed = true;
    return cache;
  }
  cache.children = std::move(refs);
  cache.loaded = true;
  return cache;
}

bool AstNodeView::Test_Readable() const { return Get_Cache().loaded; }

const std::string& AstNodeView::Get_LoadError() const { return Get_Cache().error; }

std::string AstNodeView::Get_Kind() const { return Get_Cache().node.kind; }

std::string AstNodeView::Get_Role() const { return Get_Cache().node.role; }

std::string AstNodeView::Get_Text() const { return Get_Cache().node.text; }

SourceSpan AstNodeView::Get_Span() const { return Get_Cache().node.span; }

std::size_t AstNodeView::Get_ChildCount() const { return Get_Cache().children.size(); }

AstNodeView AstNodeView::Get_Child(std::size_t index) const {
  const Cache& cache = Get_Cache();
  if (index >= cache.children.size()) return AstNodeView();
  return AstNodeView(store_, cache.children[index]);
}

bool AstNodeView::Test_HasAttribute(const std::string& key) const {
  const Cache& cache = Get_Cache();
  for (const auto& attribute : cache.node.attributes) {
    if (attribute.first == key) return true;
  }
  return false;
}

std::string AstNodeView::Get_Attribute(const std::string& key,
                                       const std::string& fallback) const {
  const Cache& cache = Get_Cache();
  for (const auto& attribute : cache.node.attributes) {
    if (attribute.first == key) return attribute.second;
  }
  return fallback;
}

}  // namespace postprover
