#pragma once

#include <string>
#include <utility>
#include <vector>

namespace postprover {

struct XmlNode {
  std::string name;
  std::vector<std::pair<std::string, std::string>> attributes;
  std::vector<XmlNode> children;
  std::string text;
  int line = 0;

  const std::string* Get_Attribute(const std::string& key) const {
    for (const auto& item : attributes) {
      if (item.first == key) return &item.second;
    }
    return nullptr;
  }

  std::vector<const XmlNode*> Get_ChildrenByName(const std::string& childName) const {
    std::vector<const XmlNode*> out;
    for (const auto& child : children) {
      if (child.name == childName) out.push_back(&child);
    }
    return out;
  }

  const XmlNode* Get_FirstChild(const std::string& childName) const {
    for (const auto& child : children) {
      if (child.name == childName) return &child;
    }
    return nullptr;
  }
};

// Parses a UTF-8 XML document.  The parser is intentionally small but supports
// declarations, comments, CDATA, entities, attributes and self closing tags.
bool ConvertFrom_Xml(const std::string& text, XmlNode& root, std::string& error);

}  // namespace postprover
