#include "lean/parser.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <sstream>

namespace postprover {
namespace lean {
namespace {

std::string ConvertTo_TrimmedText(const std::string& value) {
  std::size_t begin = 0;
  while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
  std::size_t end = value.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
  return value.substr(begin, end - begin);
}

bool Test_Error(const std::vector<Diagnostic>& diagnostics) {
  for (const auto& diagnostic : diagnostics) {
    if (diagnostic.severity == Severity::Error) return true;
  }
  return false;
}

bool Test_OpenBracket(const std::string& text) {
  return text == "(" || text == "[" || text == "{" || text == "\xE2\x9F\xA8" ||
         text == "\xE2\xA6\x83" || text == "\xE2\x81\x85" ||
         text == "\xE2\x9F\xAA" || text == "\xE2\x80\xB9";  // ⟪ ‹
}

bool Test_CloseBracket(const std::string& text) {
  return text == ")" || text == "]" || text == "}" || text == "\xE2\x9F\xA9" ||
         text == "\xE2\xA6\x84" || text == "\xE2\x81\x86" ||
         text == "\xE2\x9F\xAB" || text == "\xE2\x80\xBA";  // ⟫ ›
}

const char* Get_ClosingBracket(const std::string& text) {
  if (text == "(") return ")";
  if (text == "[") return "]";
  if (text == "{") return "}";
  if (text == "\xE2\x9F\xA8") return "\xE2\x9F\xA9";
  if (text == "\xE2\xA6\x83") return "\xE2\xA6\x84";
  if (text == "\xE2\x81\x85") return "\xE2\x81\x86";
  if (text == "\xE2\x9F\xAA") return "\xE2\x9F\xAB";
  if (text == "\xE2\x80\xB9") return "\xE2\x80\xBA";
  return nullptr;
}

}  // namespace

Parser::Parser(std::string path, std::string source, Options options)
    : path_(std::move(path)), source_(std::move(source)), options_(std::move(options)) {
  eof_.kind = TokenKind::EndOfFile;
}

// ---------------------------------------------------------------------------
// Token helpers
// ---------------------------------------------------------------------------

const Token& Parser::Get_Token(std::size_t lookahead) const {
  const std::size_t index = position_ + lookahead;
  if (index < tokens_.size()) return tokens_[index];
  return eof_;
}

bool Parser::Test_Token(const std::string& text, std::size_t lookahead) const { return Get_Token(lookahead).text == text; }

bool Parser::Test_TokenKind(TokenKind kind, std::size_t lookahead) const { return Get_Token(lookahead).kind == kind; }

bool Parser::Test_End() const { return Get_Token().kind == TokenKind::EndOfFile; }

Token Parser::Read_Token() {
  Token token = Get_Token();
  if (position_ < tokens_.size() && token.kind != TokenKind::EndOfFile) ++position_;
  return token;
}

bool Parser::Read_TokenIf(const std::string& text) {
  if (!Test_Token(text)) return false;
  Read_Token();
  return true;
}

bool Parser::Read_RequiredToken(const std::string& text, const std::string& code, const std::string& message) {
  if (Read_TokenIf(text)) return true;
  Write_Error(Get_Token(), code, message);
  if (Test_CloseBracket(text)) Skip_To_ClosingBracket(text);
  return false;
}

void Parser::Skip_To_ClosingBracket(const std::string& close) {
  // Consume a broken construct up to its closing bracket so the rest of the
  // declaration can still be parsed.  Stop at the next top-level command
  // instead of swallowing the remainder of the file.
  const int startColumn = Get_TokenColumn(Get_Token());
  int depth = 0;
  std::size_t consumed = 0;
  while (!Test_End() && consumed < 8192) {
    const Token& token = Get_Token();
    const std::string& text = token.text;
    if (text == "end") return;
    if (depth == 0 && text == close) {
      Read_Token();
      return;
    }
    if (token.lineBreakBefore && Get_TokenColumn(token) <= startColumn &&
        Test_CommandStart(token)) {
      return;
    }
    if (Test_OpenBracket(text)) {
      ++depth;
    } else if (Test_CloseBracket(text)) {
      if (depth > 0) --depth;
    }
    Read_Token();
    ++consumed;
  }
}

bool Parser::Test_AbsoluteBarStart() const {
  if (absoluteBarDisabled_) return false;
  if (!Test_Token("|")) return false;
  int depth = 0;
  std::size_t scanned = 0;
  std::size_t matchIndex = tokens_.size();
  for (std::size_t index = position_ + 1; index < tokens_.size() && scanned < 4096; ++index, ++scanned) {
    const Token& token = tokens_[index];
    if (token.kind == TokenKind::EndOfFile) return false;
    if (token.text == "=>" || token.text == ":=") return false;
    if (token.text == "|" && depth == 0) {
      matchIndex = index;
      break;
    }
    if (Test_OpenBracket(token.text)) {
      ++depth;
      continue;
    }
    if (Test_CloseBracket(token.text)) {
      if (depth > 0) --depth;
      continue;
    }
  }
  if (matchIndex == tokens_.size()) return false;
  // Distinguish equation arms `| p₁ | p₂ => body` from an absolute value that
  // is applied to an argument.  If a `=>` appears later on the same line the
  // leading `|` opens an equation arm, not an absolute value.
  for (std::size_t index = matchIndex + 1; index < tokens_.size(); ++index) {
    const Token& token = tokens_[index];
    if (token.kind == TokenKind::EndOfFile) break;
    if (token.lineBreakBefore) break;
    if (token.text == "=>") return false;
    if (token.text == ":=") break;
  }
  return true;
}

bool Parser::Test_Stop(const Stop& stop, std::size_t lookahead) const {
  const Token& token = Get_Token(lookahead);
  if (token.kind == TokenKind::EndOfFile) return true;
  for (const auto& terminator : stop.terminators) {
    if (token.text == terminator) {
      // `|` also introduces absolute values.  Prefer the absolute-value
      // reading when a matching bar appears on the same line.
      if (terminator == "|") {
        if (lookahead == 0 && Test_AbsoluteBarStart()) continue;
        if (lookahead != 0 && !token.lineBreakBefore) continue;
      }
      return true;
    }
  }
  return Test_LayoutBoundary(stop, lookahead);
}

bool Parser::Test_TextTerminator(const Stop& stop, std::size_t lookahead) const {
  const Token& token = Get_Token(lookahead);
  if (token.kind == TokenKind::EndOfFile) return true;
  for (const auto& terminator : stop.terminators) {
    if (token.text == terminator) {
      if (terminator == "|") {
        if (lookahead == 0 && Test_AbsoluteBarStart()) continue;
        if (lookahead != 0 && !token.lineBreakBefore) continue;
      }
      return true;
    }
  }
  return false;
}

bool Parser::Test_LayoutBoundary(const Stop& stop, std::size_t lookahead) const {
  if (stop.minColumn <= 0) return false;
  const Token& token = Get_Token(lookahead);
  if (!token.lineBreakBefore) return false;
  if (stop.allowInfixContinuation) {
    OperatorInfo info;
    if (Find_Operator(token.text, info) && info.arity == 2) return false;
    // A binder type may also continue with an application argument on the next
    // line, e.g. `∃ b : localGroupAlgebra\n  (Q.w j), ...`.
    if (Test_OpenBracket(token.text)) return false;
  }
  if (stop.inclusive) return static_cast<int>(token.span.begin.column) <= stop.minColumn;
  return static_cast<int>(token.span.begin.column) < stop.minColumn;
}

bool Parser::Test_LineDedent(int column) const {
  const Token& token = Get_Token();
  return token.lineBreakBefore && static_cast<int>(token.span.begin.column) < column;
}

int Parser::Get_TokenColumn(const Token& token) const { return static_cast<int>(token.span.begin.column); }

int Parser::Get_DeclarationColumn(std::size_t startToken) const {
  if (startToken >= tokens_.size()) return Get_TokenColumn(Get_Token());
  std::size_t index = startToken;
  while (index > 0 && !tokens_[index].lineBreakBefore) --index;
  return static_cast<int>(tokens_[index].span.begin.column);
}

// ---------------------------------------------------------------------------
// Diagnostics and nodes
// ---------------------------------------------------------------------------

void Parser::Write_Error(const Token& token, const std::string& code, const std::string& message) {
  Diagnostic diagnostic;
  // In lenient mode unsupported syntax is recorded but does not fail the file:
  // the analysis is best effort on large Mathlib-style corpora.
  diagnostic.severity = lenient_ ? Severity::Warning : Severity::Error;
  diagnostic.code = code;
  diagnostic.message = message;
  diagnostic.file = path_;
  diagnostic.span.begin = token.span.begin;
  diagnostic.span.end = token.span.end;
  diagnostics_.push_back(std::move(diagnostic));
}

void Parser::Write_Warning(const Token& token, const std::string& code, const std::string& message) {
  Diagnostic diagnostic;
  diagnostic.severity = Severity::Warning;
  diagnostic.code = code;
  diagnostic.message = message;
  diagnostic.file = path_;
  diagnostic.span.begin = token.span.begin;
  diagnostic.span.end = token.span.end;
  diagnostics_.push_back(std::move(diagnostic));
}

AstNode Parser::New_Node(const std::string& kind) { return AstNode(kind); }

void Parser::Complete_Node(AstNode& node, std::size_t startToken) {
  if (startToken < tokens_.size()) {
    node.span.begin = tokens_[startToken].span.begin;
  }
  if (position_ > startToken && position_ <= tokens_.size()) {
    node.span.end = tokens_[position_ - 1].span.end;
  } else if (startToken < tokens_.size()) {
    node.span.end = tokens_[startToken].span.end;
  }
}

void Parser::Add_Trivia(AstNode& node, const std::string& doc, const std::vector<AstNode>& attributes,
                          const std::vector<std::string>& modifiers) {
  if (!doc.empty()) {
    AstNode docNode("Lean.Doc", "doc");
    docNode.text = doc;
    node.Add_Child(std::move(docNode));
  }
  for (const auto& attribute : attributes) {
    AstNode copy = attribute;
    copy.role = "attribute";
    node.Add_Child(std::move(copy));
  }
  if (!modifiers.empty()) {
    std::string joined;
    for (const auto& modifier : modifiers) {
      if (!joined.empty()) joined.push_back(',');
      joined += modifier;
      AstNode modifierNode("Lean.Modifier", "modifier");
      modifierNode.text = modifier;
      node.Add_Child(std::move(modifierNode));
    }
    node.Set_Attribute("modifiers", joined);
  }
}

bool Parser::Test_CommandStart(const Token& token) const {
  static const std::set<std::string> starters = {
      "import",       "namespace",     "section",        "end",          "open",
      "export",       "variable",      "variables",      "universe",     "universes",
      "set_option",   "attribute",     "omit",           "include",      "mutual",
      "deriving",     "initialize",    "builtin_initialize", "def",      "theorem",
      "lemma",        "example",       "abbrev",         "opaque",       "axiom",
      "constant",     "instance",      "inductive",      "structure",    "class",
      "syntax",       "notation",      "notation3",      "macro",        "macro_rules",
      "elab",         "elab_rules",    "infixl",         "infixr",       "infix",
      "prefix",       "postfix",       "noncomputable",  "private",      "protected",
      "partial",      "unsafe",        "local",          "scoped",
  };
  if (token.text == "#" || token.text == "@") return true;
  return starters.find(token.text) != starters.end();
}

void Parser::Move_NextCommand(std::size_t commandColumn) {
  while (!Test_End()) {
    if (Test_Token("end") && static_cast<int>(Get_Token().span.begin.column) <= static_cast<int>(commandColumn)) return;
    if (Get_Token().lineBreakBefore && static_cast<int>(Get_Token().span.begin.column) <= static_cast<int>(commandColumn) &&
        Test_CommandStart(Get_Token())) {
      return;
    }
    Read_Token();
  }
}

bool Parser::Test_Modifier(const std::string& text) const {
  static const std::set<std::string> modifiers = {
      "private", "protected", "noncomputable", "partial", "unsafe", "local", "scoped", "nonrec",
  };
  return modifiers.find(text) != modifiers.end();
}

// ---------------------------------------------------------------------------
// Trivia
// ---------------------------------------------------------------------------

void Parser::Read_Trivia(std::string& doc, std::vector<AstNode>& attributes,
                           std::vector<std::string>& modifiers) {
  doc.clear();
  attributes.clear();
  modifiers.clear();
  for (;;) {
    bool progress = false;
    while (!Test_End() && Get_Token().kind == TokenKind::DocComment) {
      if (!doc.empty()) doc.push_back('\n');
      doc += Get_Token().value;
      Read_Token();
      progress = true;
    }
    if (Test_Token("@") && Test_Token("[", 1)) {
      attributes.push_back(Read_Attribute());
      progress = true;
      continue;
    }
    if (Get_Token().kind == TokenKind::Keyword && Test_Modifier(Get_Token().text)) {
      modifiers.push_back(Get_Token().text);
      Read_Token();
      progress = true;
      continue;
    }
    if (!progress) break;
  }
}

AstNode Parser::Read_Attribute() { return Read_AttributeBody(true); }

AstNode Parser::Read_AttributeBody(bool atSign) {
  std::size_t start = position_;
  AstNode list("Lean.AttributeList");
  list.Set_Attribute("syntax", atSign ? "@[...]" : "[...]");
  if (atSign) Read_TokenIf("@");
  if (!Read_TokenIf("[")) {
    Write_Error(Get_Token(), "lean.parse.attribute", "expected '[' after '@'");
    Complete_Node(list, start);
    return list;
  }
  while (!Test_End() && !Test_Token("]")) {
    if (Read_TokenIf(",")) continue;
    if (Test_Token("]")) break;
    AstNode entry("Lean.Attribute");
    std::size_t entryStart = position_;
    if (Get_Token().kind == TokenKind::Identifier || Get_Token().kind == TokenKind::Keyword) {
      entry.text = !Get_Token().value.empty() ? Get_Token().value : Get_Token().text;
      Read_Token();
      while (Test_Token(".") && Get_Token(1).kind == TokenKind::Identifier) {
        Read_Token();
        entry.text.push_back('.');
        entry.text += Get_Token(1).value.empty() ? Get_Token(1).text : Get_Token(1).value;
        Read_Token();
      }
    } else {
      entry.text = Get_Token().text;
      Read_Token();
    }
    std::string arguments;
    int depth = 0;
    while (!Test_End()) {
      if (depth == 0 && (Test_Token(",") || Test_Token("]"))) break;
      Token token = Read_Token();
      if (depth > 0 || !arguments.empty()) arguments.push_back(' ');
      arguments += token.text;
      if (Test_OpenBracket(token.text)) ++depth;
      if (Test_CloseBracket(token.text) && depth > 0) --depth;
    }
    entry.Set_Attribute("arguments", ConvertTo_TrimmedText(arguments));
    Complete_Node(entry, entryStart);
    list.Add_Child(std::move(entry));
  }
  Read_RequiredToken("]", "lean.parse.attribute", "expected ']' at the end of an attribute list");
  Complete_Node(list, start);
  return list;
}

AstNode Parser::Read_NameNode(const std::string& role) {
  std::size_t start = position_;
  AstNode node("Lean.Name", role);
  node.text = Read_NameText();
  Complete_Node(node, start);
  return node;
}

std::string Parser::Read_NameText() {
  if (Get_Token().kind != TokenKind::Identifier && Get_Token().kind != TokenKind::Keyword) {
    Write_Error(Get_Token(), "lean.parse.name", "expected an identifier");
    return {};
  }
  std::string name = !Get_Token().value.empty() ? Get_Token().value : Get_Token().text;
  Read_Token();
  while (Test_Token(".") && (Get_Token(1).kind == TokenKind::Identifier ||
                             Get_Token(1).kind == TokenKind::Keyword)) {
    Read_Token();
    name.push_back('.');
    name += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
    Read_Token();
  }
  if (!Get_Token().lineBreakBefore && Test_Token("!")) {
    name.push_back('!');
    Read_Token();
  }
  return name;
}

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

void Parser::Register_Operator(const std::string& symbol, int precedence, Associativity associativity,
                              int arity) {
  OperatorInfo info;
  info.precedence = precedence;
  info.associativity = associativity;
  info.arity = arity;
  operators_[symbol] = info;
}

void Parser::Register_BuiltinOperator() {
  operators_.clear();
  Register_Operator("->", 25, Associativity::Right, 2);
  Register_Operator("\xE2\x86\x92", 25, Associativity::Right, 2);      // →
  Register_Operator("\xE2\x9F\xB6", 25, Associativity::Right, 2);      // ⟶
  Register_Operator("\xE2\xA5\xA4", 25, Associativity::Right, 2);      // ⥤
  Register_Operator("\xE2\x9F\xB9", 25, Associativity::Right, 2);      // ⟹
  Register_Operator("\xE2\x89\xAB", 55, Associativity::Left, 2);       // ≫
  Register_Operator("\xE2\x87\x92", 25, Associativity::Right, 2);      // ⇒
  Register_Operator("\xE2\x86\xA6", 25, Associativity::Right, 2);      // ↦
  Register_Operator("\xE2\x86\x94", 20, Associativity::Left, 2);       // ↔
  Register_Operator("\xE2\x87\x94", 20, Associativity::Left, 2);       // ⇔
  Register_Operator("\xE2\x88\xA8", 30, Associativity::Left, 2);       // ∨
  Register_Operator("||", 30, Associativity::Left, 2);
  Register_Operator("\xE2\x88\xA7", 35, Associativity::Left, 2);       // ∧
  Register_Operator("&&", 35, Associativity::Left, 2);
  Register_Operator("=", 50, Associativity::Left, 2);
  Register_Operator("==", 50, Associativity::Left, 2);
  Register_Operator("\xE2\x89\xA0", 50, Associativity::Left, 2);       // ≠
  Register_Operator("<", 50, Associativity::Left, 2);
  Register_Operator(">", 50, Associativity::Left, 2);
  Register_Operator("\xE2\x89\xA4", 50, Associativity::Left, 2);       // ≤
  Register_Operator("\xE2\x89\xA5", 50, Associativity::Left, 2);       // ≥
  Register_Operator("\xE2\x88\x88", 50, Associativity::Left, 2);       // ∈
  Register_Operator("\xE2\x88\x89", 50, Associativity::Left, 2);       // ∉
  Register_Operator("\xE2\x8A\x86", 50, Associativity::Left, 2);       // ⊆
  Register_Operator("\xE2\x8A\x82", 50, Associativity::Left, 2);       // ⊂
  Register_Operator("\xE2\x89\x88", 50, Associativity::Left, 2);       // ≈
  Register_Operator("\xE2\x89\xA1", 50, Associativity::Left, 2);       // ≡
  Register_Operator("\xE2\x88\xA3", 50, Associativity::Left, 2);       // ∣
  Register_Operator("++", 65, Associativity::Right, 2);
  Register_Operator("::", 67, Associativity::Right, 2);
  Register_Operator("+", 65, Associativity::Left, 2);
  Register_Operator("-", 65, Associativity::Left, 2);
  Register_Operator("*", 70, Associativity::Left, 2);
  Register_Operator("/", 70, Associativity::Left, 2);
  Register_Operator("%", 70, Associativity::Left, 2);
  Register_Operator("^", 75, Associativity::Right, 2);
  Register_Operator("\xE2\x88\x98", 60, Associativity::Right, 2);      // ∘
  Register_Operator("\xE2\x8A\x97", 70, Associativity::Left, 2);       // ⊗
  Register_Operator("\xE2\x8A\x95", 65, Associativity::Left, 2);       // ⊕
  Register_Operator("\xE2\x8A\x99", 70, Associativity::Left, 2);       // ⊙
  Register_Operator("\xE2\xAC\x9D", 75, Associativity::Left, 2);       // ⬝
  Register_Operator("$", 5, Associativity::Right, 2);
  Register_Operator("<|", 5, Associativity::Right, 2);
  Register_Operator("|>", 5, Associativity::Left, 2);
  Register_Operator(">>=", 55, Associativity::Left, 2);
  Register_Operator(">>", 60, Associativity::Left, 2);
  Register_Operator("<<", 60, Associativity::Left, 2);
  Register_Operator("..", 55, Associativity::NonAssoc, 2);
  Register_Operator("\xE2\x8A\xA2", 10, Associativity::Left, 2);       // ⊢
  Register_Operator("\xE2\x8A\xA8", 10, Associativity::Left, 2);       // ⊨
  Register_Operator("\xE2\x81\xBB\xC2\xB9", 100, Associativity::Left, 1);  // ⁻¹
  Register_Operator("!", 100, Associativity::Left, 1);
  Register_Operator("?", 100, Associativity::Left, 1);
}

bool Parser::Find_Operator(const std::string& symbol, OperatorInfo& info) const {
  auto it = operators_.find(symbol);
  if (it == operators_.end()) return false;
  info = it->second;
  return true;
}

// ---------------------------------------------------------------------------
// File and commands
// ---------------------------------------------------------------------------

ParseResult Parser::ConvertFrom_Source() {
  Lexer lexer(source_, path_);
  tokens_ = lexer.ConvertTo_Token();
  diagnostics_ = lexer.Get_Diagnostic();
  strict_ = Get_OptionBoolean(options_, "strict", false);
  lenient_ = Get_OptionBoolean(options_, "lenient", false);
  position_ = 0;
  Register_BuiltinOperator();

  AstNode file = ConvertFrom_SourceFile();
  ParseResult result;
  result.ast = std::move(file);
  result.diagnostics = std::move(diagnostics_);
  result.ok = !Test_Error(result.diagnostics);
  result.tokenCount = tokens_.empty() ? 0 : static_cast<std::uint64_t>(tokens_.size() - 1);
  return result;
}

AstNode Parser::ConvertFrom_SourceFile() {
  AstNode file("Lean.File");
  file.Set_Attribute("language", "Lean 4");
  while (!Test_End()) {
    if (Test_Token("end")) {
      Write_Warning(Get_Token(), "lean.parse.unexpected-end", "unexpected 'end' at top level");
      Read_Token();
      continue;
    }
    std::size_t before = position_;
    const std::size_t diagnosticsBefore = diagnostics_.size();
    const int commandColumn = Get_TokenColumn(Get_Token());
    AstNode command = Read_Command();
    if (!command.Test_Empty()) file.Add_Child(std::move(command));
    if (position_ == before) {
      Write_Error(Get_Token(), "lean.parse.stuck", "unable to make progress while parsing a command");
      Read_Token();
    } else if (diagnostics_.size() > diagnosticsBefore) {
      // The command was only partially understood: resynchronise on the next
      // top-level command instead of letting the error cascade into its
      // neighbours.
      Move_NextCommand(static_cast<std::size_t>(commandColumn));
    }
  }
  Complete_Node(file, 0);
  return file;
}

AstNode Parser::Read_Command() {
  std::size_t start = position_;
  std::string doc;
  std::vector<AstNode> attributes;
  std::vector<std::string> modifiers;
  Read_Trivia(doc, attributes, modifiers);
  if (Test_End() || Test_Token("end")) return {};

  const std::string keyword = Get_Token().text;
  const int commandColumn = Get_TokenColumn(Get_Token());
  AstNode node;

  if (keyword == "import") {
    node = Read_Import();
  } else if (keyword == "namespace") {
    node = Read_Namespace(false);
  } else if (keyword == "section") {
    node = Read_Namespace(true);
  } else if (keyword == "open") {
    node = Read_Open(false);
  } else if (keyword == "export") {
    node = Read_Open(true);
  } else if (keyword == "variable" || keyword == "variables") {
    node = Read_Variable();
  } else if (keyword == "universe" || keyword == "universes") {
    node = Read_Universe();
  } else if (keyword == "set_option") {
    node = Read_SetOption();
  } else if (keyword == "attribute") {
    node = Read_AttributeCommand();
  } else if (keyword == "omit" || keyword == "include") {
    node = Read_IncludeOmit(keyword);
  } else if (keyword == "mutual") {
    node = Read_Mutual();
  } else if (keyword == "deriving") {
    node = Read_DerivingCommand();
  } else if (keyword == "initialize" || keyword == "builtin_initialize") {
    node = Read_Initialize();
  } else if (keyword == "def" || keyword == "theorem" || keyword == "lemma" || keyword == "example" ||
             keyword == "abbrev" || keyword == "opaque" || keyword == "axiom" || keyword == "constant" ||
             keyword == "instance" || keyword == "inductive" || keyword == "structure" || keyword == "class") {
    node = Read_Declaration(modifiers, attributes, start);
  } else if (keyword == "syntax" || keyword == "notation" || keyword == "notation3" || keyword == "macro" ||
             keyword == "macro_rules" || keyword == "elab" || keyword == "elab_rules" || keyword == "infixl" ||
             keyword == "infixr" || keyword == "infix" || keyword == "prefix" || keyword == "postfix" ||
             keyword == "declare_syntax_cat" || keyword == "binder_predicate" ||
             keyword == "register_option" || keyword == "proof_wanted") {
    node = Read_NotationCommand();
  } else if (keyword == "#") {
    node = Read_HashCommand();
  } else {
    if (strict_) {
      Write_Error(Get_Token(), "lean.parse.unknown-command", "unrecognized command starting with '" + Get_Token().text + "'");
    }
    std::string raw = Read_RawText(commandColumn);
    node = New_Node(raw.empty() ? "Lean.Command.Unknown" : "Lean.Command.Raw");
    node.text = raw.empty() ? Get_Token().text : raw;
    if (raw.empty()) Read_Token();
    Complete_Node(node, start);
  }

  if (!node.Test_Empty()) {
    Add_Trivia(node, doc, attributes, modifiers);
    if (start < tokens_.size()) node.span.begin = tokens_[start].span.begin;
  }
  return node;
}

AstNode Parser::Read_Import() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Import");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // import
  if (Test_Token("runtime") || Test_Token("all")) {
    node.Set_Attribute("modifier", Get_Token().text);
    Read_Token();
  }
  bool any = false;
  while (!Test_End()) {
    if (Test_Token("end")) break;
    if (Get_Token().lineBreakBefore) break;
    if (Get_Token().kind != TokenKind::Identifier) break;
    node.Add_Child(Read_NameNode("module"));
    any = true;
    if (Get_Token().lineBreakBefore) break;
  }
  if (!any) {
    Write_Error(Get_Token(), "lean.parse.import", "expected a module name after 'import'");
  }
  (void)column;
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Namespace(bool isSection) {
  std::size_t start = position_;
  AstNode node(isSection ? "Lean.Command.Section" : "Lean.Command.Namespace");
  Read_Token();
  std::string name;
  if (!Test_End() && !Test_Token("end") && Get_Token().kind == TokenKind::Identifier) {
    AstNode nameNode = Read_NameNode("name");
    name = nameNode.text;
    node.Add_Child(std::move(nameNode));
  }
  bool closed = false;
  while (!Test_End() && !Test_Token("end")) {
    std::size_t before = position_;
    const std::size_t diagnosticsBefore = diagnostics_.size();
    const int childColumn = Get_TokenColumn(Get_Token());
    AstNode command = Read_Command();
    if (!command.Test_Empty()) {
      command.role = "body";
      node.Add_Child(std::move(command));
    }
    if (position_ == before) {
      Read_Token();
    } else if (diagnostics_.size() > diagnosticsBefore) {
      Move_NextCommand(static_cast<std::size_t>(childColumn));
    }
  }
  if (Read_TokenIf("end")) {
    closed = true;
    if (Get_Token().kind == TokenKind::Identifier && !Get_Token().lineBreakBefore) {
      AstNode endName = Read_NameNode("endName");
      if (!name.empty() && !endName.text.empty() && endName.text != name) {
        Write_Warning(Get_Token(), "lean.parse.end-name", "closing name '" + endName.text + "' does not match '" + name + "'");
      }
      node.Add_Child(std::move(endName));
    }
  }
  if (!closed && !Test_End()) {
    Write_Error(Get_Token(), "lean.parse.unterminated-block",
          std::string("missing 'end' for ") + (isSection ? "section" : "namespace"));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Open(bool isExport) {
  std::size_t start = position_;
  AstNode node(isExport ? "Lean.Command.Export" : "Lean.Command.Open");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  if (!isExport && Read_TokenIf("scoped")) node.Set_Attribute("scoped", "true");

  while (!Test_End() && !Test_Token("in")) {
    if (Test_Token("end")) break;
    if (Get_Token().lineBreakBefore) break;
    if (Test_Token("(")) {
      AstNode clause = Read_BalancedBlock("clause");
      node.Add_Child(std::move(clause));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      const std::string& text = Get_Token().text;
      if (text == "hiding" || text == "renaming") {
        Read_Token();
        AstNode clause("Lean.OpenClause", "clause");
        clause.text = text + " " + Read_RawText(column, {"in"});
        Complete_Node(clause, start);
        node.Add_Child(std::move(clause));
        break;
      }
      node.Add_Child(Read_NameNode("module"));
      continue;
    }
    if (Get_Token().lineBreakBefore) break;
    break;
  }

  if (Read_TokenIf("in")) {
    AstNode body = Read_Command();
    if (!body.Test_Empty()) {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Variable() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Variable");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  while (!Test_End()) {
    if (Test_Token("end")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode binder = Read_BareBinder(true);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Universe() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Universe");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  while (!Test_End()) {
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode level("Lean.UniverseLevel", "level");
      level.text = Read_NameText();
      node.Add_Child(std::move(level));
      if (Test_Token(">") || Test_Token("<") || Test_Token("=") || Test_Token("\xE2\x89\xA5") || Test_Token("\xE2\x89\xA4")) {
        std::string op = Read_Token().text;
        std::string rhs;
        if (Get_Token().kind == TokenKind::Identifier) rhs = Read_NameText();
        AstNode constraint("Lean.UniverseConstraint", "constraint");
        constraint.text = op + " " + rhs;
        node.Add_Child(std::move(constraint));
      }
      continue;
    }
    if (Test_Token("(")) {
      node.Add_Child(Read_BalancedBlock("level"));
      continue;
    }
    break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_SetOption() {
  std::size_t start = position_;
  AstNode node("Lean.Command.SetOption");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  if (Get_Token().kind == TokenKind::Identifier) {
    node.Set_Attribute("option", Read_NameText());
  } else {
    Write_Error(Get_Token(), "lean.parse.set-option", "expected an option name after 'set_option'");
  }
  if (!Test_End() && !Test_Token("in") && !(Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column)) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {"in"};
    AstNode value = Read_Term(0, stop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
  }
  if (Read_TokenIf("in")) {
    AstNode body = Read_Command();
    if (!body.Test_Empty()) {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_AttributeCommand() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Attribute");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  if (Test_Token("[")) {
    AstNode list = Read_AttributeBody(false);
    list.role = "attributes";
    node.Add_Child(std::move(list));
  }
  while (!Test_End()) {
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_Token("in") || Test_Token("end")) break;
    if (Get_Token().kind == TokenKind::Identifier) {
      node.Add_Child(Read_NameNode("name"));
      continue;
    }
    break;
  }
  if (Read_TokenIf("in")) {
    AstNode body = Read_Command();
    if (!body.Test_Empty()) {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_IncludeOmit(const std::string& keyword) {
  std::size_t start = position_;
  AstNode node("Lean.Command.IncludeOmit");
  node.text = keyword;
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  while (!Test_End()) {
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Get_Token().kind == TokenKind::Identifier) {
      node.Add_Child(Read_NameNode("name"));
      continue;
    }
    break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Mutual() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Mutual");
  Read_Token();
  bool closed = false;
  while (!Test_End() && !Test_Token("end")) {
    std::size_t before = position_;
    const std::size_t diagnosticsBefore = diagnostics_.size();
    const int childColumn = Get_TokenColumn(Get_Token());
    AstNode command = Read_Command();
    if (!command.Test_Empty()) {
      command.role = "body";
      node.Add_Child(std::move(command));
    }
    if (position_ == before) {
      Read_Token();
    } else if (diagnostics_.size() > diagnosticsBefore) {
      Move_NextCommand(static_cast<std::size_t>(childColumn));
    }
  }
  if (Read_TokenIf("end")) {
    closed = true;
    if (Get_Token().kind == TokenKind::Identifier && !Get_Token().lineBreakBefore) {
      node.Add_Child(Read_NameNode("endName"));
    }
  }
  if (!closed) Write_Error(Get_Token(), "lean.parse.unterminated-block", "missing 'end' for 'mutual'");
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_DerivingCommand() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Deriving");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();
  if (Test_Token("instance")) {
    Read_Token();
    node.kind = "Lean.Command.DerivingInstance";
    while (!Test_End()) {
      if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
      if (Read_TokenIf(",")) continue;
      if (Test_Token("for")) {
        Read_Token();
        Stop stop;
        stop.minColumn = column;
        stop.inclusive = true;
        AstNode target = Read_Term(0, stop);
        if (!target.Test_Empty()) {
          target.role = "for";
          node.Add_Child(std::move(target));
        }
        break;
      }
      if (Get_Token().kind == TokenKind::Identifier) {
        node.Add_Child(Read_NameNode("class"));
        continue;
      }
      break;
    }
  } else {
    while (!Test_End()) {
      if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
      if (Read_TokenIf(",")) continue;
      if (Test_Token("for")) {
        Read_Token();
        Stop stop;
        stop.minColumn = column;
        stop.inclusive = true;
        AstNode target = Read_Term(0, stop);
        if (!target.Test_Empty()) {
          target.role = "for";
          node.Add_Child(std::move(target));
        }
        break;
      }
      if (Get_Token().kind == TokenKind::Identifier) {
        node.Add_Child(Read_NameNode("class"));
        continue;
      }
      break;
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Initialize() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Initialize");
  const int column = Get_TokenColumn(Get_Token());
  node.text = Get_Token().text;
  Read_Token();
  if (Get_Token().kind == TokenKind::Identifier) node.Add_Child(Read_NameNode("name"));
  if (Read_TokenIf(":")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {":="};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }
  if (Read_TokenIf(":=")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    AstNode value = Read_Term(0, stop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_HashCommand() {
  std::size_t start = position_;
  AstNode node("Lean.Command.Hash");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // '#'
  std::string name;
  if (Get_Token().kind == TokenKind::Identifier || Get_Token().kind == TokenKind::Keyword) {
    name = Get_Token().text;
    Read_Token();
  }
  node.text = "#" + name;
  if (Test_Token("(")) node.Add_Child(Read_BalancedBlock("config"));
  if (name == "guard_msgs" && Read_TokenIf("in")) {
    AstNode body = Read_Command();
    if (!body.Test_Empty()) {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
    Complete_Node(node, start);
    return node;
  }
  Stop stop;
  stop.minColumn = column;
  stop.inclusive = true;
  while (!Test_Stop(stop)) {
    if (Test_Token("end")) break;
    std::size_t before = position_;
    AstNode argument = Read_Term(0, stop);
    if (!argument.Test_Empty()) {
      argument.role = "argument";
      node.Add_Child(std::move(argument));
    }
    if (position_ == before) break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_NotationCommand() {
  std::size_t start = position_;
  const std::string keyword = Get_Token().text;
  const int column = Get_TokenColumn(Get_Token());
  AstNode node("Lean.Command.Notation");
  node.Set_Attribute("keyword", keyword);
  Read_Token();

  int precedence = 65;
  bool sawPrecedence = false;
  if (Read_TokenIf(":")) {
    if (Get_Token().kind == TokenKind::Number) {
      precedence = std::atoi(Get_Token().text.c_str());
      Read_Token();
      sawPrecedence = true;
    } else if (Get_Token().kind == TokenKind::Identifier) {
      const std::string text = Get_Token().text;
      if (text == "max") precedence = 1024;
      else if (text == "min") precedence = 1;
      else precedence = std::atoi(text.c_str());
      Read_Token();
      sawPrecedence = true;
    }
  }
  if (sawPrecedence) node.Set_Attribute("precedence", std::to_string(precedence));

  if (keyword == "infixl" || keyword == "infixr" || keyword == "infix" || keyword == "prefix" ||
      keyword == "postfix") {
    std::string symbol;
    if (Get_Token().kind == TokenKind::String) {
      symbol = ConvertTo_TrimmedText(Get_Token().value);
      Read_Token();
    } else {
      Write_Error(Get_Token(), "lean.parse.notation", "expected a string literal symbol");
      Complete_Node(node, start);
      return node;
    }
    if (!symbol.empty()) {
      if (keyword == "infixl") {
        Register_Operator(symbol, precedence, Associativity::Left, 2);
        node.Set_Attribute("fixity", "infixl");
      } else if (keyword == "infixr") {
        Register_Operator(symbol, precedence, Associativity::Right, 2);
        node.Set_Attribute("fixity", "infixr");
      } else if (keyword == "infix") {
        Register_Operator(symbol, precedence, Associativity::Left, 2);
        node.Set_Attribute("fixity", "infix");
      } else if (keyword == "prefix") {
        Register_Operator(symbol, precedence, Associativity::Right, 1);
        node.Set_Attribute("fixity", "prefix");
      } else {
        Register_Operator(symbol, precedence, Associativity::Left, 1);
        node.Set_Attribute("fixity", "postfix");
      }
    }
    node.Set_Attribute("symbol", symbol);
    if (Read_TokenIf("=>")) {
      Stop stop;
      stop.minColumn = column;
      stop.inclusive = true;
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (keyword == "notation" || keyword == "notation3") {
    AstNode pattern("Lean.SyntaxPattern", "pattern");
    std::string raw;
    std::vector<std::string> parts;
    int depth = 0;
    while (!Test_End()) {
      if (depth == 0) {
        if (Test_Token("=>") || Test_Token("end")) break;
        if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
      }
      Token token = Read_Token();
      if (!raw.empty()) raw.push_back(token.lineBreakBefore ? '\n' : ' ');
      raw += token.text;
      parts.push_back(token.text);
      if (Test_OpenBracket(token.text)) ++depth;
      if (Test_CloseBracket(token.text) && depth > 0) --depth;
    }
    pattern.text = raw;
    Complete_Node(pattern, start);
    node.Add_Child(std::move(pattern));

    std::string symbol;
    std::string fixity;
    if (parts.size() == 2 && parts[0].size() >= 2 && parts[0].front() == '"' && parts[1] != "=>") {
      symbol = ConvertTo_TrimmedText(parts[0].substr(1, parts[0].size() - 2));
      fixity = "prefix";
      Register_Operator(symbol, precedence, Associativity::Right, 1);
    } else if (parts.size() == 2 && parts[1].size() >= 2 && parts[1].front() == '"') {
      symbol = ConvertTo_TrimmedText(parts[1].substr(1, parts[1].size() - 2));
      fixity = "postfix";
      Register_Operator(symbol, precedence, Associativity::Left, 1);
    } else if (parts.size() == 3 && parts[1].size() >= 2 && parts[1].front() == '"') {
      symbol = ConvertTo_TrimmedText(parts[1].substr(1, parts[1].size() - 2));
      fixity = "infix";
      Register_Operator(symbol, precedence, Associativity::Left, 2);
    }
    if (!symbol.empty()) {
      node.Set_Attribute("symbol", symbol);
      node.Set_Attribute("fixity", fixity);
    }
    if (Read_TokenIf("=>")) {
      Stop stop;
      stop.minColumn = column;
      stop.inclusive = true;
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  node.kind = "Lean.Command.Syntax";
  node.text = keyword + Read_RawText(column);
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_BalancedBlock(const std::string& role) {
  std::size_t start = position_;
  AstNode node("Lean.Raw", role);
  std::string raw;
  std::vector<std::string> stack;
  bool started = false;
  while (!Test_End()) {
    Token token = Read_Token();
    if (!raw.empty()) raw.push_back(token.lineBreakBefore ? '\n' : ' ');
    raw += token.text;
    if (const char* close = Get_ClosingBracket(token.text)) {
      stack.push_back(close);
      started = true;
    } else if (Test_CloseBracket(token.text)) {
      if (!stack.empty() && stack.back() == token.text) stack.pop_back();
      started = true;
    } else if (!started) {
      break;
    }
    if (started && stack.empty()) break;
  }
  node.text = raw;
  Complete_Node(node, start);
  return node;
}

std::string Parser::Read_RawText(int column, const std::vector<std::string>& extraTerminators) {
  std::string raw;
  std::vector<std::string> stack;
  while (!Test_End()) {
    const Token& token = Get_Token();
    if (stack.empty()) {
      if (token.lineBreakBefore && Get_TokenColumn(token) <= column) break;
      if (Test_Token("end")) break;
      bool stop = false;
      for (const auto& terminator : extraTerminators) {
        if (token.text == terminator) {
          stop = true;
          break;
        }
      }
      if (stop) break;
    }
    Token consumed = Read_Token();
    if (!raw.empty()) raw.push_back(consumed.lineBreakBefore ? '\n' : ' ');
    raw += consumed.text;
    if (const char* close = Get_ClosingBracket(consumed.text)) {
      stack.push_back(close);
    } else if (Test_CloseBracket(consumed.text)) {
      if (!stack.empty() && stack.back() == consumed.text) stack.pop_back();
    }
  }
  return raw;
}

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------

AstNode Parser::Read_Declaration(const std::vector<std::string>& modifiers,
                                 const std::vector<AstNode>& attributes, std::size_t startToken) {
  const std::string keyword = Get_Token().text;
  if (keyword == "class" && Test_Token("inductive", 1)) {
    Read_Token();  // class
    AstNode node = Read_Inductive(modifiers, attributes, startToken);
    node.Set_Attribute("class", "true");
    return node;
  }
  // `class abbrev X := Parent₁, Parent₂` is a class abbreviation, not a
  // structure declaration.
  if (keyword == "class" && Test_Token("abbrev", 1)) {
    Read_Token();  // class
    AstNode node = Read_Definition("Lean.Decl.Abbrev", "abbrev", modifiers, attributes, startToken);
    node.Set_Attribute("class", "true");
    return node;
  }
  if (keyword == "structure" || keyword == "class") {
    return Read_Structure(keyword == "class", modifiers, attributes, startToken);
  }
  if (keyword == "inductive") {
    return Read_Inductive(modifiers, attributes, startToken);
  }

  std::string kind = "Lean.Decl.Def";
  if (keyword == "theorem" || keyword == "lemma") kind = "Lean.Decl.Theorem";
  else if (keyword == "example") kind = "Lean.Decl.Example";
  else if (keyword == "abbrev") kind = "Lean.Decl.Abbrev";
  else if (keyword == "opaque") kind = "Lean.Decl.Opaque";
  else if (keyword == "axiom" || keyword == "constant") kind = "Lean.Decl.Axiom";
  else if (keyword == "instance") kind = "Lean.Decl.Instance";
  return Read_Definition(kind, keyword, modifiers, attributes, startToken);
}

AstNode Parser::Read_Definition(const std::string& kind, const std::string& keyword,
                                    const std::vector<std::string>& modifiers,
                                    const std::vector<AstNode>& attributes, std::size_t startToken) {
  (void)modifiers;
  (void)attributes;
  AstNode node(kind);
  node.text = keyword;
  // Layout is anchored to the physical line of the declaration keyword, so a
  // preceding multi-line doc comment (possibly after `open ... in`) does not
  // distort the column used for continuation lines.
  const int column = Get_DeclarationColumn(position_);
  Read_Token();  // declaration keyword

  if (keyword != "example") {
    if (keyword == "instance") {
      // Instance configuration such as `(priority := 100)` precedes the name.
      while (Test_Token("(") && Get_Token(1).kind == TokenKind::Identifier &&
             Test_Token(":=", 2)) {
        node.Add_Child(Read_BalancedBlock("config"));
      }
      if (Get_Token().kind == TokenKind::Identifier) {
        node.Add_Child(Read_NameNode("name"));
      }
    } else {
      AstNode name = Read_NameNode("name");
      if (name.text.empty()) {
        // Recover at the next command boundary.
        Move_NextCommand(static_cast<std::size_t>(column));
        Complete_Node(node, startToken);
        return node;
      }
      node.Add_Child(std::move(name));
    }
  }

  Read_UniverseParameter(node);

  while (!Test_End()) {
    if (Test_Token(":" ) || Test_Token(":=") || Test_Token("|") || Test_Token("where") || Test_Token("deriving") ||
        Test_Token("termination_by") || Test_Token("decreasing_by") || Test_Token("end")) {
      break;
    }
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode binder = Read_BareBinder(false);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }

  if (Read_TokenIf(":")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {":=", "|", "where", "deriving", "termination_by", "decreasing_by"};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }

  if (Read_TokenIf(":=")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {"where", "deriving", "termination_by", "decreasing_by", "|"};
    AstNode body = Read_Term(0, stop);
    if (body.Test_Empty()) {
      Write_Error(Get_Token(), "lean.parse.expression", "expected an expression after ':='");
    } else {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
    // `abbrev X := Parent₁, Parent₂` lists parent classes after the body.
    if (kind == "Lean.Decl.Abbrev") {
      while (!Test_End() && Test_Token(",")) {
        Read_Token();
        AstNode parent = Read_Term(0, stop);
        if (parent.Test_Empty()) break;
        parent.role = "parent";
        node.Add_Child(std::move(parent));
      }
    }
  } else if (Test_Token("|")) {
    AstNode body = Read_EquationList(column);
    body.role = "body";
    node.Add_Child(std::move(body));
  } else if (Read_TokenIf("where")) {
    AstNode body = kind == "Lean.Decl.Instance" ? Read_InstanceField(column) : Read_WhereBlock(column);
    body.role = "body";
    node.Add_Child(std::move(body));
  } else if (keyword != "axiom" && keyword != "constant") {
    if (!Test_End() && !Test_Token("end") && !Test_Token("deriving") && !Test_Token("termination_by") &&
        !Test_Token("decreasing_by")) {
      Write_Error(Get_Token(), "lean.parse.declaration-body",
            "expected ':=' , '|' or 'where' in the declaration body");
      Move_NextCommand(static_cast<std::size_t>(column));
    }
  }

  Read_PostDeclarationClause(node, column);
  Complete_Node(node, startToken);
  return node;
}

AstNode Parser::Read_Structure(bool isClass, const std::vector<std::string>& modifiers,
                                   const std::vector<AstNode>& attributes, std::size_t startToken) {
  (void)modifiers;
  (void)attributes;
  AstNode node(isClass ? "Lean.Decl.Class" : "Lean.Decl.Structure");
  const int column = Get_DeclarationColumn(position_);
  node.text = Get_Token().text;
  Read_Token();

  AstNode name = Read_NameNode("name");
  if (name.text.empty()) {
    Move_NextCommand(static_cast<std::size_t>(column));
    Complete_Node(node, startToken);
    return node;
  }
  node.Add_Child(std::move(name));
  Read_UniverseParameter(node);

  while (!Test_End()) {
    if (Test_Token("extends") || Test_Token("where") || Test_Token("deriving") || Test_Token("end")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode binder = Read_BareBinder(false);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }

  if (Read_TokenIf("extends")) {
    while (!Test_End()) {
      Stop stop;
      stop.minColumn = column;
      stop.inclusive = true;
      stop.terminators = {",", "where", "deriving"};
      AstNode parent = Read_Term(0, stop);
      if (parent.Test_Empty()) break;
      parent.role = "extends";
      node.Add_Child(std::move(parent));
      if (!Read_TokenIf(",")) break;
    }
  }

  if (Read_TokenIf("where")) {
    AstNode fields = Read_StructureField(column);
    fields.role = "body";
    node.Add_Child(std::move(fields));
  }

  Read_PostDeclarationClause(node, column);
  Complete_Node(node, startToken);
  return node;
}

AstNode Parser::Read_Inductive(const std::vector<std::string>& modifiers,
                               const std::vector<AstNode>& attributes, std::size_t startToken) {
  (void)modifiers;
  (void)attributes;
  AstNode node("Lean.Decl.Inductive");
  const int column = Get_DeclarationColumn(position_);
  node.text = Get_Token().text;
  Read_Token();

  AstNode name = Read_NameNode("name");
  if (name.text.empty()) {
    Move_NextCommand(static_cast<std::size_t>(column));
    Complete_Node(node, startToken);
    return node;
  }
  node.Add_Child(std::move(name));
  Read_UniverseParameter(node);

  while (!Test_End()) {
    if (Test_Token(":") || Test_Token("where") || Test_Token("|") || Test_Token("deriving") || Test_Token("end")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode binder = Read_BareBinder(false);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }

  if (Read_TokenIf(":")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {"where", "|", "deriving"};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }

  // A doc comment may directly precede the constructors even when the
  // declaration omits `where`.
  std::string trailingDoc;
  std::vector<AstNode> trailingAttributes;
  std::vector<std::string> trailingModifiers;
  Read_Trivia(trailingDoc, trailingAttributes, trailingModifiers);
  if (!trailingDoc.empty()) node.Set_Attribute("doc", trailingDoc);

  if (Read_TokenIf("where") || Test_Token("|")) {
    if (Test_Token("|")) {
      // Constructors without the 'where' keyword.
    }
    AstNode constructors = Read_ConstructorList(column);
    constructors.role = "body";
    node.Add_Child(std::move(constructors));
  }

  Read_PostDeclarationClause(node, column);
  Complete_Node(node, startToken);
  return node;
}

void Parser::Read_UniverseParameter(AstNode& node) {
  if (!Test_Token(".") || !Test_Token("{", 1)) return;
  Read_Token();
  Read_Token();
  std::string joined;
  while (!Test_End() && !Test_Token("}")) {
    if (Read_TokenIf(",")) continue;
    if (Get_Token().kind == TokenKind::Identifier) {
      if (!joined.empty()) joined.push_back(',');
      joined += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
      Read_Token();
      continue;
    }
    break;
  }
  Read_RequiredToken("}", "lean.parse.universe-parameters", "expected '}' after universe parameters");
  if (!joined.empty()) node.Set_Attribute("universeParameters", joined);
}

void Parser::Read_PostDeclarationClause(AstNode& node, int declarationColumn) {
  for (;;) {
    if (Test_Token("where")) {
      Read_Token();
      AstNode where = Read_WhereBlock(declarationColumn);
      where.role = "where";
      node.Add_Child(std::move(where));
      continue;
    }
    if (Test_Token("deriving")) {
      if (Test_Token("instance", 1)) break;  // 'deriving instance ...' is a standalone command
      AstNode deriving = Read_DerivingClause();
      deriving.role = "deriving";
      node.Add_Child(std::move(deriving));
      continue;
    }
    if (Test_Token("termination_by") || Test_Token("decreasing_by")) {
      std::size_t start = position_;
      std::string keyword = Read_Token().text;
      AstNode clause("Lean.DeclarationClause", keyword);
      clause.text = Read_RawText(declarationColumn);
      Complete_Node(clause, start);
      node.Add_Child(std::move(clause));
      continue;
    }
    break;
  }
}

AstNode Parser::Read_DerivingClause() {
  std::size_t start = position_;
  AstNode node("Lean.Deriving");
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // deriving
  while (!Test_End()) {
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Read_TokenIf(",")) continue;
    if (Test_Token("for")) {
      Read_Token();
      Stop stop;
      stop.minColumn = column;
      stop.inclusive = true;
      AstNode target = Read_Term(0, stop);
      if (!target.Test_Empty()) {
        target.role = "for";
        node.Add_Child(std::move(target));
      }
      break;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      node.Add_Child(Read_NameNode("class"));
      continue;
    }
    break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_WhereBlock(int parentColumn) {
  AstNode container("Lean.Where");
  const int blockColumn = Get_TokenColumn(Get_Token());
  while (!Test_End()) {
    if (Test_Token("end") || Test_Token("deriving") || Test_Token("termination_by") || Test_Token("decreasing_by")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= parentColumn && Test_CommandStart(Get_Token())) break;
    // Fields may be separated by `;` on a single line:
    // `where opens _ := ⊤; transition _ _ := 1`.
    if (Read_TokenIf(";")) continue;
    std::size_t triviaStart = position_;
    std::string doc;
    std::vector<AstNode> attributes;
    std::vector<std::string> modifiers;
    Read_Trivia(doc, attributes, modifiers);
    if (Test_End() || Test_Token("end")) break;
    // The doc comment may precede a new top-level command; re-check the
    // layout break now that trivia has been consumed.
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= parentColumn &&
        Test_CommandStart(Get_Token())) {
      break;
    }

    std::size_t before = position_;
    if (Test_CommandStart(Get_Token())) {
      // Let Read_Command consume its own trivia so declarations keep their
      // documentation and attributes.
      position_ = triviaStart;
      AstNode command = Read_Command();
      if (!command.Test_Empty()) {
        command.role = "where";
        container.Add_Child(std::move(command));
      }
    } else {
      // Field-style auxiliary definitions such as `len L hL := by ...`.
      AstNode field = Read_Field();
      Add_Trivia(field, doc, attributes, modifiers);
      field.role = "where";
      if (!field.Test_Empty()) container.Add_Child(std::move(field));
    }
    if (position_ == before) break;
  }
  return container;
}

AstNode Parser::Read_StructureField(int parentColumn) {
  AstNode container("Lean.StructureFields");
  const int blockColumn = Get_TokenColumn(Get_Token());
  std::vector<AstNode> pendingBinders;
  while (!Test_End()) {
    if (Test_Token("end") || Test_Token("deriving")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= parentColumn && Test_CommandStart(Get_Token())) break;
    if (Read_TokenIf(";")) continue;
    if (!Get_Token().lineBreakBefore && !container.children.empty() && Get_Token().kind != TokenKind::Identifier) break;

    std::string doc;
    std::vector<AstNode> attributes;
    std::vector<std::string> modifiers;
    Read_Trivia(doc, attributes, modifiers);

    if (Test_End() || Test_Token("deriving") || Test_Token("end")) break;
    // A doc comment may precede a new top-level command; re-check the layout
    // break now that trivia has been consumed.
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= parentColumn &&
        Test_CommandStart(Get_Token())) {
      break;
    }
    if (Test_Token("[")) {
      // Instance fields such as `[fin : ∀ n, Fintype (X n)]`.
      AstNode field = Read_BinderGroup();
      Add_Trivia(field, doc, attributes, modifiers);
      field.role = "field";
      container.Add_Child(std::move(field));
      continue;
    }
    if (Get_Token().kind != TokenKind::Identifier) {
      if (Test_BinderGroupStart()) {
        // Leading binders of a field, e.g. `(ChosenIndex) x : ...`.
        AstNode binder = Read_BinderGroup();
        binder.role = "binder";
        pendingBinders.push_back(std::move(binder));
        continue;
      }
      if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
      Write_Error(Get_Token(), "lean.parse.structure-field", "expected a structure field name");
      Read_Token();
      continue;
    }
    AstNode field = Read_Field();
    for (auto& binder : pendingBinders) field.Add_Child(std::move(binder));
    pendingBinders.clear();
    Add_Trivia(field, doc, attributes, modifiers);
    field.role = "field";
    container.Add_Child(std::move(field));
  }
  return container;
}

AstNode Parser::Read_InstanceField(int parentColumn) {
  AstNode fields = Read_StructureField(parentColumn);
  fields.kind = "Lean.InstanceFields";
  return fields;
}

AstNode Parser::Read_Field() {
  std::size_t start = position_;
  AstNode node("Lean.StructureField");
  const int column = Get_TokenColumn(Get_Token());
  AstNode name = Read_NameNode("name");
  node.Add_Child(std::move(name));

  while (!Test_End()) {
    if (Test_Token(":") || Test_Token(":=") || Test_Token("end") || Test_Token("deriving")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode binder = Read_BareBinder(false);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }

  if (Read_TokenIf(":")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {":=", "deriving", "end"};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }
  if (Read_TokenIf(":=")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {"deriving", "end"};
    AstNode value = Read_Term(0, stop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
  } else if (Test_Token("|")) {
    // Structure fields may be defined by equations instead of `:=`.
    AstNode body = Read_EquationList(column);
    body.role = "value";
    node.Add_Child(std::move(body));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_ConstructorList(int parentColumn) {
  AstNode container("Lean.Constructors");
  int blockColumn = Get_TokenColumn(Get_Token());
  while (!Test_End()) {
    if (Test_Token("end") || Test_Token("deriving")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= parentColumn && !Test_Token("|") &&
        Test_CommandStart(Get_Token())) {
      break;
    }

    std::string doc;
    std::vector<AstNode> attributes;
    std::vector<std::string> modifiers;
    Read_Trivia(doc, attributes, modifiers);
    if (Read_TokenIf("|")) {
      // The bar may be separated from its constructor by more trivia.
      std::string afterDoc;
      std::vector<AstNode> afterAttributes;
      std::vector<std::string> afterModifiers;
      Read_Trivia(afterDoc, afterAttributes, afterModifiers);
      if (!afterDoc.empty()) {
        if (!doc.empty()) doc.push_back('\n');
        doc += afterDoc;
      }
      attributes.insert(attributes.end(), afterAttributes.begin(), afterAttributes.end());
      modifiers.insert(modifiers.end(), afterModifiers.begin(), afterModifiers.end());
    } else if (!container.children.empty()) {
      break;
    }
    if (Test_End() || Test_Token("deriving") || Test_Token("end")) break;
    if (Get_Token().kind != TokenKind::Identifier) {
      Write_Error(Get_Token(), "lean.parse.constructor", "expected a constructor name");
      break;
    }
    AstNode constructor = Read_Constructor();
    Add_Trivia(constructor, doc, attributes, modifiers);
    constructor.role = "constructor";
    container.Add_Child(std::move(constructor));

    if (Test_Token("|")) continue;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) >= blockColumn) {
      if (Get_Token().kind == TokenKind::Identifier) continue;
    }
    break;
  }
  return container;
}

AstNode Parser::Read_Constructor() {
  std::size_t start = position_;
  AstNode node("Lean.Constructor");
  const int column = Get_TokenColumn(Get_Token());
  node.Add_Child(Read_NameNode("name"));

  while (!Test_End()) {
    if (Test_Token(":") || Test_Token("|") || Test_Token("deriving") || Test_Token("end")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= column) break;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier) {
      AstNode binder = Read_BareBinder(false);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }

  if (Read_TokenIf(":")) {
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.terminators = {"|", "deriving", "end"};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_EquationList(int declarationColumn) {
  AstNode block("Lean.EquationBlock");
  const int blockColumn = Get_TokenColumn(Get_Token());
  while (Test_Token("|")) {
    std::size_t start = position_;
    Read_Token();  // '|'
    AstNode equation("Lean.Equation");
    Stop patternStop;
    patternStop.minColumn = blockColumn;
    patternStop.inclusive = true;
    patternStop.terminators = {",", "=>", ":=", "|"};
    while (!Test_End() && !Test_Token("=>") && !Test_Token(":=")) {
      std::size_t before = position_;
      AstNode pattern = Read_Pattern(0, patternStop);
      if (!pattern.Test_Empty()) {
        pattern.role = "pattern";
        equation.Add_Child(std::move(pattern));
      }
      // Multiple alternative patterns for one equation:
      // `| p₁ | p₂ => rhs` (same line only).
      if (Test_Token("|") && !Get_Token().lineBreakBefore) {
        Read_Token();
        continue;
      }
      if (!Read_TokenIf(",")) {
        if (position_ == before) break;
        break;
      }
    }
    if (Read_TokenIf("=>") || Read_TokenIf(":=")) {
      Stop bodyStop;
      bodyStop.minColumn = blockColumn;
      bodyStop.inclusive = true;
      bodyStop.terminators = {"|", "where", "deriving", "termination_by", "decreasing_by"};
      AstNode rhs = Read_Term(0, bodyStop);
      if (!rhs.Test_Empty()) {
        rhs.role = "rhs";
        equation.Add_Child(std::move(rhs));
      }
    } else {
      Write_Error(Get_Token(), "lean.parse.equation", "expected '=>' in an equation");
    }
    Complete_Node(equation, start);
    block.Add_Child(std::move(equation));
    if (!Test_Token("|")) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
  }
  (void)declarationColumn;
  return block;
}

bool Parser::Test_BinderGroupStart(std::size_t lookahead) const {
  const std::string& text = Get_Token(lookahead).text;
  return text == "(" || text == "{" || text == "[" || text == "\xE2\xA6\x83";
}

bool Parser::Test_BinderRelation(const std::string& text) const {
  static const std::set<std::string> relations = {
      "=", "\xE2\x89\xA0", "<", ">", "\xE2\x89\xA4", "\xE2\x89\xA5",
      "\xE2\x88\x88", "\xE2\x88\x89", "\xE2\x8A\x86", "\xE2\x8A\x82",
      "\xE2\x8A\x87", "\xE2\x8A\x83", "\xE2\x88\xBC", "\xE2\x88\xA3",
      "\xE2\x89\x83", "\xE2\x89\x85", "\xE2\x89\x88", "\xE2\x89\xA1",
      "\xE2\x86\x92", "\xE2\x86\x94",
  };
  return relations.find(text) != relations.end();
}

AstNode Parser::Read_BareBinder(bool allowType) {
  std::size_t start = position_;
  AstNode binder("Lean.Binder");
  binder.Set_Attribute("kind", "explicit");

  bool anyName = false;
  while (!Test_End() && (Get_Token().kind == TokenKind::Identifier || Get_Token().text == "_")) {
    AstNode name("Lean.Name", "name");
    name.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
    Read_Token();
    binder.Add_Child(std::move(name));
    anyName = true;
    if (!allowType) break;
    if (Test_Token(":") || Test_Token(":=") || Test_BinderRelation(Get_Token().text)) break;
    if (Get_Token().lineBreakBefore) break;
  }
  if (!anyName) {
    Complete_Node(binder, start);
    return binder;
  }

  // Pattern binding such as `h@⟨j, hj⟩` in `fun`/`have` binders.
  if (Test_Token("@")) {
    const std::size_t atStart = position_;
    Read_Token();
    AstNode pattern = Read_PatternAtom(Stop{});
    if (!pattern.Test_Empty()) {
      pattern.role = "pattern";
      binder.Add_Child(std::move(pattern));
    } else {
      position_ = atStart;
    }
  }

  if (allowType && Read_TokenIf(":")) {
    const int column = Get_TokenColumn(Get_Token());
    Stop stop;
    stop.minColumn = column;
    stop.inclusive = true;
    stop.allowInfixContinuation = true;
    stop.terminators = {",", "=>", "\xE2\x86\xA6", "|", ")", "}", "]", "\xE2\x9F\xA9", "\xE2\xA6\x84"};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      binder.Add_Child(std::move(type));
    }
  } else if (allowType && Test_BinderRelation(Get_Token().text)) {
    AstNode relation("Lean.BinderRelation", "relation");
    relation.text = Read_Token().text;
    Stop stop;
    stop.allowInfixContinuation = true;
    stop.terminators = {",", "=>", "\xE2\x86\xA6", "|", ")", "}", "]", "\xE2\x9F\xA9", "\xE2\xA6\x84"};
    AstNode value = Read_Term(0, stop);
    if (!value.Test_Empty()) {
      value.role = "value";
      relation.Add_Child(std::move(value));
    }
    binder.Add_Child(std::move(relation));
  }
  Complete_Node(binder, start);
  return binder;
}

AstNode Parser::Read_BinderGroup() {
  std::size_t start = position_;
  AstNode binder("Lean.Binder");
  const std::string open = Get_Token().text;
  std::string close = ")";
  std::string kind = "explicit";
  if (open == "{") {
    close = "}";
    kind = "implicit";
  } else if (open == "[") {
    close = "]";
    kind = "instance";
  } else if (open == "\xE2\xA6\x83") {
    close = "\xE2\xA6\x84";
    kind = "strictImplicit";
  }
  binder.Set_Attribute("kind", kind);
  Read_Token();  // opening bracket

  // Is there a type ascription at the top level of this group?
  bool hasColon = false;
  int depth = 1;
  for (std::size_t index = position_; index < tokens_.size(); ++index) {
    const std::string& text = tokens_[index].text;
    if (Test_OpenBracket(text)) {
      ++depth;
    } else if (Test_CloseBracket(text)) {
      --depth;
      if (depth == 0) break;
    } else if (depth == 1 && text == ":") {
      hasColon = true;
      break;
    }
  }

  if (!hasColon && kind == "instance") {
    Stop stop;
    stop.terminators = {close, ":="};
    AstNode type = Read_Term(0, stop);
    if (!type.Test_Empty()) {
      type.role = "type";
      binder.Add_Child(std::move(type));
    }
  } else {
    bool anyName = false;
    while (!Test_End() && !Test_Token(":") && !Test_Token(":=") && !Test_Token(close)) {
      if (Get_Token().kind != TokenKind::Identifier) break;
      AstNode name("Lean.Name", "name");
      name.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
      Read_Token();
      binder.Add_Child(std::move(name));
      anyName = true;
    }
    // Explicit parameters of an instance binder, e.g.
    // `[reduction (i) : IsReduced (W i).left]`.
    while (Test_Token("(") || Test_Token("{") || Test_Token("[") ||
           Test_Token("\xE2\xA6\x83")) {
      AstNode param = Read_BinderGroup();
      param.role = "param";
      binder.Add_Child(std::move(param));
    }
    if (anyName && Test_Token(",")) {
      // Tuple/pattern binder such as `fun (q, u) ↦ ...`.
      binder.Set_Attribute("kind", "pattern");
      while (!Test_End() && !Test_Token(close)) {
        if (Read_TokenIf(",")) continue;
        std::size_t before = position_;
        Stop stop;
        stop.terminators = {",", close};
        AstNode item = Read_Term(0, stop);
        if (!item.Test_Empty()) {
          item.role = "item";
          binder.Add_Child(std::move(item));
        }
        if (position_ == before) Read_Token();
      }
      Read_RequiredToken(close, "lean.parse.binder",
                         "expected '" + close + "' at the end of a binder");
      Complete_Node(binder, start);
      return binder;
    }
    if (anyName && Test_BinderRelation(Get_Token().text)) {
      // Binder with a predicate, e.g. `(y ∈ C)` in `∀ᵉ (y ∈ C), ...`.
      AstNode relation("Lean.BinderRelation", "relation");
      relation.text = Read_Token().text;
      Stop stop;
      stop.terminators = {",", close};
      AstNode value = Read_Term(0, stop);
      if (!value.Test_Empty()) {
        value.role = "value";
        relation.Add_Child(std::move(value));
      }
      binder.Add_Child(std::move(relation));
    } else if (Read_TokenIf(":")) {
      Stop stop;
      stop.terminators = {close, ":="};
      AstNode type = Read_Term(0, stop);
      if (!type.Test_Empty()) {
        type.role = "type";
        binder.Add_Child(std::move(type));
      }
    } else if (!anyName) {
      Stop stop;
      stop.terminators = {",", close, ":="};
      while (!Test_End() && !Test_Token(close)) {
        if (Read_TokenIf(",")) continue;
        std::size_t before = position_;
        AstNode type = Read_Term(0, stop);
        if (!type.Test_Empty()) {
          type.role = "type";
          binder.Add_Child(std::move(type));
        }
        if (position_ == before) Read_Token();
      }
    }
    if (Read_TokenIf(":=")) {
      Stop stop;
      stop.terminators = {close};
      AstNode value = Read_Term(0, stop);
      if (!value.Test_Empty()) {
        value.role = "default";
        binder.Add_Child(std::move(value));
      }
    }
  }

  Read_RequiredToken(close, "lean.parse.binder", "expected '" + close + "' at the end of a binder");
  Complete_Node(binder, start);
  return binder;
}

}  // namespace lean
}  // namespace postprover
