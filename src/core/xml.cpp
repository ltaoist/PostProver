#include "postprover/xml.h"

#include <cctype>
#include <cstdint>

namespace postprover {
namespace {

class XmlParser {
 public:
  explicit XmlParser(const std::string& text) : text_(text) {}

  bool Read_Document(XmlNode& root, std::string& error) {
    Skip_Bom();
    Skip_Misc();
    if (Test_End()) {
      error = "empty XML document";
      return false;
    }
    if (!Read_Element(root, error)) return false;
    Skip_Misc();
    if (!Test_End()) {
      error = Get_Description("unexpected trailing content");
      return false;
    }
    return true;
  }

 private:
  bool Test_End() const { return index_ >= text_.size(); }
  char Get_Character(std::size_t offset = 0) const {
    return index_ + offset < text_.size() ? text_[index_ + offset] : '\0';
  }
  bool Test_Prefix(const char* value) const {
    std::size_t length = 0;
    while (value[length] != '\0') ++length;
    return text_.compare(index_, length, value) == 0;
  }
  void Move_Next() {
    if (index_ >= text_.size()) return;
    if (text_[index_] == '\n') {
      ++line_;
      column_ = 1;
    } else {
      ++column_;
    }
    ++index_;
  }
  void Move_Next(std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) Move_Next();
  }
  void Skip_Space() {
    while (!Test_End() && std::isspace(static_cast<unsigned char>(Get_Character()))) Move_Next();
  }

  std::string Get_Description(const std::string& message) const {
    return "line " + std::to_string(line_) + ", column " + std::to_string(column_) + ": " + message;
  }

  void Skip_Bom() {
    if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF &&
        static_cast<unsigned char>(text_[1]) == 0xBB && static_cast<unsigned char>(text_[2]) == 0xBF) {
      Move_Next(3);
    }
  }

  void Skip_Misc() {
    for (;;) {
      Skip_Space();
      if (Test_Prefix("<!--")) {
        Skip_Comment();
      } else if (Test_Prefix("<?")) {
        Skip_Until("?>");
      } else if (Test_Prefix("<!DOCTYPE") || Test_Prefix("<!doctype")) {
        Skip_Doctype();
      } else {
        break;
      }
    }
  }

  void Skip_Comment() {
    Move_Next(4);
    while (!Test_End() && !Test_Prefix("-->")) Move_Next();
    if (Test_Prefix("-->")) Move_Next(3);
  }

  void Skip_Until(const char* terminator) {
    while (!Test_End() && !Test_Prefix(terminator)) Move_Next();
    if (Test_Prefix(terminator)) {
      std::size_t length = 0;
      while (terminator[length] != '\0') ++length;
      Move_Next(length);
    }
  }

  void Skip_Doctype() {
    int bracketDepth = 0;
    while (!Test_End()) {
      char c = Get_Character();
      if (c == '[') ++bracketDepth;
      if (c == ']') --bracketDepth;
      if (c == '>' && bracketDepth <= 0) {
        Move_Next();
        return;
      }
      Move_Next();
    }
  }

  bool Read_Name(std::string& out, std::string& error) {
    out.clear();
    while (!Test_End()) {
      char c = Get_Character();
      bool valid = std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':' || c == '-' ||
                   c == '.' || static_cast<unsigned char>(c) >= 0x80;
      if (!valid) break;
      out.push_back(c);
      Move_Next();
    }
    if (out.empty()) {
      error = Get_Description("expected a name");
      return false;
    }
    return true;
  }

  static void Add_Utf8(std::string& out, std::uint32_t codepoint) {
    if (codepoint <= 0x7F) {
      out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
  }

  std::string ConvertFrom_Entity(const std::string& input, std::string& error) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
      if (input[i] != '&') {
        out.push_back(input[i]);
        continue;
      }
      std::size_t semicolon = input.find(';', i + 1);
      if (semicolon == std::string::npos) {
        error = Get_Description("unterminated entity reference");
        return out;
      }
      std::string entity = input.substr(i + 1, semicolon - i - 1);
      if (entity == "lt") {
        out.push_back('<');
      } else if (entity == "gt") {
        out.push_back('>');
      } else if (entity == "amp") {
        out.push_back('&');
      } else if (entity == "quot") {
        out.push_back('"');
      } else if (entity == "apos") {
        out.push_back('\'');
      } else if (!entity.empty() && entity[0] == '#') {
        std::uint32_t codepoint = 0;
        bool hex = entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
        std::size_t start = hex ? 2 : 1;
        for (std::size_t j = start; j < entity.size(); ++j) {
          char c = entity[j];
          int digit = -1;
          if (c >= '0' && c <= '9') digit = c - '0';
          else if (hex && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
          else if (hex && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
          if (digit < 0) {
            error = Get_Description("invalid numeric entity");
            return out;
          }
          codepoint = codepoint * (hex ? 16u : 10u) + static_cast<std::uint32_t>(digit);
        }
        Add_Utf8(out, codepoint);
      } else {
        error = Get_Description("unknown entity &" + entity + ";");
        return out;
      }
      i = semicolon;
    }
    return out;
  }

  bool Read_AttributeValue(std::string& out, std::string& error) {
    char quote = Get_Character();
    if (quote != '"' && quote != '\'') {
      error = Get_Description("expected quoted attribute value");
      return false;
    }
    Move_Next();
    std::string raw;
    while (!Test_End() && Get_Character() != quote) {
      if (Get_Character() == '<') {
        error = Get_Description("'<' is not allowed inside an attribute value");
        return false;
      }
      raw.push_back(Get_Character());
      Move_Next();
    }
    if (Test_End()) {
      error = Get_Description("unterminated attribute value");
      return false;
    }
    Move_Next();
    out = ConvertFrom_Entity(raw, error);
    return error.empty();
  }

  bool Read_Element(XmlNode& node, std::string& error) {
    if (Get_Character() != '<') {
      error = Get_Description("expected '<'");
      return false;
    }
    node.line = line_;
    Move_Next();
    if (!Read_Name(node.name, error)) return false;
    for (;;) {
      Skip_Space();
      if (Test_End()) {
        error = Get_Description("unterminated start tag <" + node.name + ">");
        return false;
      }
      if (Test_Prefix("/>")) {
        Move_Next(2);
        return true;
      }
      if (Get_Character() == '>') {
        Move_Next();
        break;
      }
      std::string attributeName;
      if (!Read_Name(attributeName, error)) return false;
      Skip_Space();
      if (Get_Character() != '=') {
        error = Get_Description("expected '=' after attribute " + attributeName);
        return false;
      }
      Move_Next();
      Skip_Space();
      std::string value;
      if (!Read_AttributeValue(value, error)) return false;
      node.attributes.emplace_back(std::move(attributeName), std::move(value));
    }

    // Content.
    std::string text;
    for (;;) {
      if (Test_End()) {
        error = Get_Description("unterminated element <" + node.name + ">");
        return false;
      }
      if (Test_Prefix("</")) {
        Move_Next(2);
        std::string closingName;
        if (!Read_Name(closingName, error)) return false;
        if (closingName != node.name) {
          error = Get_Description("mismatched closing tag </" + closingName + ">, expected </" + node.name + ">");
          return false;
        }
        Skip_Space();
        if (Get_Character() != '>') {
          error = Get_Description("expected '>' in closing tag");
          return false;
        }
        Move_Next();
        break;
      }
      if (Test_Prefix("<!--")) {
        Skip_Comment();
        continue;
      }
      if (Test_Prefix("<![CDATA[")) {
        Move_Next(9);
        while (!Test_End() && !Test_Prefix("]]>")) {
          text.push_back(Get_Character());
          Move_Next();
        }
        if (Test_Prefix("]]>")) Move_Next(3);
        continue;
      }
      if (Test_Prefix("<?")) {
        Skip_Until("?>");
        continue;
      }
      if (Get_Character() == '<') {
        XmlNode child;
        if (!Read_Element(child, error)) return false;
        node.children.push_back(std::move(child));
        continue;
      }
      text.push_back(Get_Character());
      Move_Next();
    }
    node.text = ConvertFrom_Entity(text, error);
    return error.empty();
  }

  const std::string& text_;
  std::size_t index_ = 0;
  int line_ = 1;
  int column_ = 1;
};

}  // namespace

bool ConvertFrom_Xml(const std::string& text, XmlNode& root, std::string& error) {
  error.clear();
  XmlParser parser(text);
  return parser.Read_Document(root, error);
}

}  // namespace postprover
