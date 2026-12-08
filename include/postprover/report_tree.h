#pragma once

// A report is a mutable tree while a task runs and an immutable PPB object
// graph once it is committed.
//
//   ReportNode := { name, title, content, children[] }
//
// `name` is unique among siblings and doubles as a path segment, `title` is the
// display heading and `content` is UTF-8 text / Markdown.  Evaluators write
// through a transaction: their nodes become visible to later evaluators only
// after Commit(); Rollback() discards every staged change.  ReportStore turns
// the committed tree into immutable PPB records after each evaluator.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace postprover {

using ReportNodeId = std::uint32_t;
constexpr ReportNodeId kInvalidReportNode = 0xFFFFFFFFu;

struct ReportNode {
  std::string name;
  std::string title;
  std::string content;
  std::vector<ReportNodeId> children;
};

class ReportTree {
 public:
  ReportTree();

  // ---- read (committed state plus the active transaction overlay) ----
  bool Test_Valid(ReportNodeId node) const;
  ReportNodeId Get_Root() const { return root_; }
  std::string Get_Name(ReportNodeId node) const;
  std::string Get_Title(ReportNodeId node) const;
  std::string Get_Content(ReportNodeId node) const;
  std::vector<ReportNodeId> Get_Children(ReportNodeId node) const;
  bool Find_Child(ReportNodeId parent, const std::string& name, ReportNodeId& out) const;
  bool Find(const std::string& path, ReportNodeId& out) const;

  // ---- transactions ----
  bool Begin_Transaction(const std::string& evaluatorId, std::string& error);
  bool Test_InTransaction() const { return inTransaction_; }
  const std::string& Get_TransactionOwner() const { return transactionOwner_; }

  bool Create_Node(ReportNodeId parent, std::string name, std::string title, ReportNodeId& out,
                   std::string& error);
  bool Set_Title(ReportNodeId node, std::string title, std::string& error);
  bool Set_Content(ReportNodeId node, std::string content, std::string& error);
  bool Append_Content(ReportNodeId node, const std::string& content, std::string& error);
  bool Commit(std::string& error);
  void Rollback();

  // ---- restore hooks used by ReportStore ----
  ReportNodeId Add_Restored_Node(std::string name, std::string title, std::string content,
                                 std::vector<ReportNodeId> children);
  void Set_Root(ReportNodeId root);

 private:
  const ReportNode* Find_Node(ReportNodeId node) const;
  ReportNode* Find_Writable_Node(ReportNodeId node);

  std::map<ReportNodeId, ReportNode> nodes_;
  std::map<ReportNodeId, ReportNode> overlay_;
  std::map<ReportNodeId, ReportNode> created_;
  ReportNodeId root_ = 0;
  ReportNodeId nextId_ = 1;
  bool inTransaction_ = false;
  std::string transactionOwner_;
};

}  // namespace postprover
