#include "postprover/report_tree.h"

#include <utility>

namespace postprover {
namespace {

ReportNode Make_Node(std::string name, std::string title, std::string content) {
  ReportNode node;
  node.name = std::move(name);
  node.title = std::move(title);
  node.content = std::move(content);
  return node;
}

}  // namespace

ReportTree::ReportTree() {
  nodes_[root_] = Make_Node("report", "report", {});
  nextId_ = 1;
}

const ReportNode* ReportTree::Find_Node(ReportNodeId node) const {
  auto created = created_.find(node);
  if (created != created_.end()) return &created->second;
  auto overlay = overlay_.find(node);
  if (overlay != overlay_.end()) return &overlay->second;
  auto committed = nodes_.find(node);
  if (committed != nodes_.end()) return &committed->second;
  return nullptr;
}

ReportNode* ReportTree::Find_Writable_Node(ReportNodeId node) {
  auto created = created_.find(node);
  if (created != created_.end()) return &created->second;
  auto overlay = overlay_.find(node);
  if (overlay != overlay_.end()) return &overlay->second;
  auto committed = nodes_.find(node);
  if (committed == nodes_.end()) return nullptr;
  // Copy-on-write: the committed node stays untouched until Commit().
  ReportNode copy = committed->second;
  auto inserted = overlay_.emplace(node, std::move(copy));
  return &inserted.first->second;
}

bool ReportTree::Test_Valid(ReportNodeId node) const { return Find_Node(node) != nullptr; }

std::string ReportTree::Get_Name(ReportNodeId node) const {
  const ReportNode* found = Find_Node(node);
  return found != nullptr ? found->name : std::string();
}

std::string ReportTree::Get_Title(ReportNodeId node) const {
  const ReportNode* found = Find_Node(node);
  return found != nullptr ? found->title : std::string();
}

std::string ReportTree::Get_Content(ReportNodeId node) const {
  const ReportNode* found = Find_Node(node);
  return found != nullptr ? found->content : std::string();
}

std::vector<ReportNodeId> ReportTree::Get_Children(ReportNodeId node) const {
  const ReportNode* found = Find_Node(node);
  return found != nullptr ? found->children : std::vector<ReportNodeId>();
}

bool ReportTree::Find_Child(ReportNodeId parent, const std::string& name, ReportNodeId& out) const {
  const ReportNode* found = Find_Node(parent);
  if (found == nullptr) return false;
  for (ReportNodeId child : found->children) {
    const ReportNode* childNode = Find_Node(child);
    if (childNode != nullptr && childNode->name == name) {
      out = child;
      return true;
    }
  }
  return false;
}

bool ReportTree::Find(const std::string& path, ReportNodeId& out) const {
  ReportNodeId current = root_;
  std::size_t begin = 0;
  while (begin < path.size()) {
    std::size_t end = path.find('/', begin);
    if (end == std::string::npos) end = path.size();
    const std::string segment = path.substr(begin, end - begin);
    begin = end + 1;
    if (segment.empty()) continue;
    ReportNodeId next = kInvalidReportNode;
    if (!Find_Child(current, segment, next)) return false;
    current = next;
  }
  out = current;
  return true;
}

bool ReportTree::Begin_Transaction(const std::string& evaluatorId, std::string& error) {
  if (inTransaction_) {
    error = "a report transaction is already active ('" + transactionOwner_ + "')";
    return false;
  }
  inTransaction_ = true;
  transactionOwner_ = evaluatorId;
  error.clear();
  return true;
}

bool ReportTree::Create_Node(ReportNodeId parent, std::string name, std::string title,
                             ReportNodeId& out, std::string& error) {
  if (!inTransaction_) {
    error = "report nodes can only be created inside a transaction";
    return false;
  }
  if (name.empty()) {
    error = "report node names must not be empty";
    return false;
  }
  const ReportNode* parentNode = Find_Node(parent);
  if (parentNode == nullptr) {
    error = "report parent node is not valid";
    return false;
  }
  for (ReportNodeId child : parentNode->children) {
    const ReportNode* sibling = Find_Node(child);
    if (sibling != nullptr && sibling->name == name) {
      error = "duplicate report node '" + name + "'";
      return false;
    }
  }
  ReportNode node = Make_Node(std::move(name), std::move(title), {});
  const ReportNodeId id = nextId_++;
  created_.emplace(id, std::move(node));
  ReportNode* writableParent = Find_Writable_Node(parent);
  if (writableParent == nullptr) {
    error = "report parent node is not writable";
    return false;
  }
  writableParent->children.push_back(id);
  out = id;
  error.clear();
  return true;
}

bool ReportTree::Set_Title(ReportNodeId node, std::string title, std::string& error) {
  if (!inTransaction_) {
    error = "report nodes can only be updated inside a transaction";
    return false;
  }
  ReportNode* found = Find_Writable_Node(node);
  if (found == nullptr) {
    error = "report node is not valid";
    return false;
  }
  found->title = std::move(title);
  error.clear();
  return true;
}

bool ReportTree::Set_Content(ReportNodeId node, std::string content, std::string& error) {
  if (!inTransaction_) {
    error = "report nodes can only be updated inside a transaction";
    return false;
  }
  ReportNode* found = Find_Writable_Node(node);
  if (found == nullptr) {
    error = "report node is not valid";
    return false;
  }
  found->content = std::move(content);
  error.clear();
  return true;
}

bool ReportTree::Append_Content(ReportNodeId node, const std::string& content, std::string& error) {
  if (!inTransaction_) {
    error = "report nodes can only be updated inside a transaction";
    return false;
  }
  ReportNode* found = Find_Writable_Node(node);
  if (found == nullptr) {
    error = "report node is not valid";
    return false;
  }
  found->content += content;
  error.clear();
  return true;
}

bool ReportTree::Commit(std::string& error) {
  if (!inTransaction_) {
    error = "no report transaction is active";
    return false;
  }
  for (auto& entry : created_) nodes_[entry.first] = std::move(entry.second);
  for (auto& entry : overlay_) nodes_[entry.first] = std::move(entry.second);
  created_.clear();
  overlay_.clear();
  inTransaction_ = false;
  transactionOwner_.clear();
  error.clear();
  return true;
}

void ReportTree::Rollback() {
  created_.clear();
  overlay_.clear();
  inTransaction_ = false;
  transactionOwner_.clear();
}

ReportNodeId ReportTree::Add_Restored_Node(std::string name, std::string title,
                                           std::string content,
                                           std::vector<ReportNodeId> children) {
  ReportNode node = Make_Node(std::move(name), std::move(title), std::move(content));
  node.children = std::move(children);
  const ReportNodeId id = nextId_++;
  nodes_.emplace(id, std::move(node));
  return id;
}

void ReportTree::Set_Root(ReportNodeId root) { root_ = root; }

}  // namespace postprover
