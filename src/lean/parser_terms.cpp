#include "lean/parser.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace postprover {
namespace lean {
namespace {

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

bool Test_SpecialSymbol(const std::string& text) {
  static const std::set<std::string> special = {
      "(", ")", "[", "]", "{", "}", ",", ";", ":", ":=", "=>", "->", "|", ".", "..", "...",
      "@", "#", "`", "``", "$", "\xE2\x9F\xA8", "\xE2\x9F\xA9", "\xE2\xA6\x83", "\xE2\xA6\x84",
      "\xE2\x9F\xAA", "\xE2\x9F\xAB",
      "\xE2\x86\x90", "<-", "\xE2\x86\x92", "\xE2\x87\x92", "\xE2\x9F\xB6",
  };
  return special.find(text) != special.end();
}

bool Test_RelationSymbol(const std::string& text) {
  static const std::set<std::string> relations = {
      "=", "\xE2\x89\xA0", "<", ">", "\xE2\x89\xA4", "\xE2\x89\xA5", "\xE2\x89\x88",
      "\xE2\x89\xA1", "\xE2\x86\x92", "\xE2\x86\x94", "\xE2\x88\x88", "\xE2\x88\x89",
      "\xE2\x8A\x86", "\xE2\x8A\x82", "\xE2\x8A\x87", "\xE2\x8A\x83", "\xE2\x88\xBC",
      "\xE2\x88\xA3", "\xE2\x89\x83", "\xE2\x89\x85", "\xE2\x8A\x91", "\xE2\x8A\x92",
      "\xE2\x89\xBA", "\xE2\x89\xBB", "\xE2\x88\xA5",
  };
  return relations.find(text) != relations.end();
}

const std::vector<std::string>& Get_RelationTerminator() {
  static const std::vector<std::string> relations = {
      "=", "\xE2\x89\xA0", "<", ">", "\xE2\x89\xA4", "\xE2\x89\xA5", "\xE2\x89\x88",
      "\xE2\x89\xA1", "\xE2\x86\x92", "\xE2\x86\x94", "\xE2\x88\x88", "\xE2\x88\x89",
      "\xE2\x8A\x86", "\xE2\x8A\x82", "\xE2\x8A\x87", "\xE2\x8A\x83", "\xE2\x88\xBC",
      "\xE2\x88\xA3", "\xE2\x89\x83", "\xE2\x89\x85", "\xE2\x8A\x91", "\xE2\x8A\x92",
      "\xE2\x89\xBA", "\xE2\x89\xBB", "\xE2\x88\xA5",
  };
  return relations;
}

bool Test_BinderRelationSymbol(const std::string& text) {
  return Test_RelationSymbol(text);
}

// True when `token` cannot continue an expression, used to decide whether a
// dangling infix operator is really a suffix (for example `Type*`).
bool Test_ExpressionEnd(const Token& token) {
  if (token.kind == TokenKind::EndOfFile) return true;
  const std::string& text = token.text;
  return text == ")" || text == "]" || text == "}" || text == "\xE2\x9F\xA9" ||
         text == "\xE2\xA6\x84" || text == "\xE2\x9F\xAB" || text == "\xE2\x80\xBA" ||
         text == "," || text == ";" || text == ":=" ||
         text == "=>" || text == "|" || text == ":" || text == "then" ||
         text == "else" || text == "with" || text == "where" || text == "deriving";
}

bool Test_BigOperatorSymbol(const std::string& text) {
  static const std::set<std::string> operators = {
      "\xE2\x88\x91",        // ∑
      "\xE2\x88\x8F",        // ∏
      "\xE2\x8B\x83",        // ⋃
      "\xE2\x8B\x82",        // ⋂
      "\xE2\xA8\x86",        // ⨆
      "\xE2\xA8\x85",        // ⨅
      "\xE2\x88\xAB",        // ∫
      "\xE2\x88\x91'",       // ∑'
      "\xE2\x88\x8F'",       // ∏'
      "\xE2\x88\x91\xE1\xB6\xA0",  // ∑ᶠ
      "\xE2\xA8\x8D",              // ⨍ average integral
  };
  if (operators.find(text) != operators.end()) return true;
  // Decorated variants share the leading big-operator character, e.g. `∫⁻`.
  static const std::vector<std::string> prefixes = {
      "\xE2\x88\x91", "\xE2\x88\x8F", "\xE2\x88\xAB", "\xE2\x8B\x83", "\xE2\x8B\x82",
      "\xE2\xA8\x86", "\xE2\xA8\x85", "\xE2\x88\x90", "\xE2\x88\x81", "\xE2\x8B\x81",
      "\xE2\x8B\x80", "\xE2\xA8\x8D",  // ⨍ average integral
  };
  for (const auto& prefix : prefixes) {
    if (text.size() > prefix.size() && text.compare(0, prefix.size(), prefix) == 0) return true;
  }
  return false;
}


std::string Get_LiteralKind(const Token& token) {
  switch (token.kind) {
    case TokenKind::Number: return "number";
    case TokenKind::String: return "string";
    case TokenKind::Character: return "character";
    default: return "literal";
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Terms
// ---------------------------------------------------------------------------

AstNode Parser::Read_Term(int minimumPrecedence, const Stop& stop) {
  if (Test_End()) return {};
  // A term that starts right after a keyword may legitimately begin at a
  // layout boundary (for example the first step of a calc chain).  Only
  // explicit token terminators block the very first token.
  if (Test_TextTerminator(stop)) return {};
  AstNode lhs = Read_Prefix(stop);
  if (lhs.Test_Empty()) return lhs;

  while (!Test_End() && !Test_Stop(stop) && !Test_Token("<;>")) {
    std::size_t before = position_;
    const Token token = Get_Token();

    OperatorInfo info;
    bool known = Find_Operator(token.text, info);

    const bool holeArgument = token.text == "?" && Get_Token(1).kind == TokenKind::Identifier;
    if (known && info.arity == 1 && !holeArgument) {
      if (info.precedence < minimumPrecedence) break;
      Read_Token();
      AstNode node("Lean.Term.Op");
      node.text = token.text;
      node.Set_Attribute("fixity", "postfix");
      node.Set_Attribute("precedence", std::to_string(info.precedence));
      lhs.role = "operand";
      node.Add_Child(std::move(lhs));
      Complete_Node(node, before);
      lhs = std::move(node);
      continue;
    }

    if (Test_ArgumentStart(token)) {
      AstNode argument = Read_Argument(stop);
      if (argument.Test_Empty()) break;
      lhs = New_Application(std::move(lhs), std::move(argument));
      continue;
    }

    if (token.text == "." && Test_Token("{", 1)) {
      Read_Token();  // '.'
      AstNode levels = Read_UniverseLevels();
      levels.role = "universes";
      lhs.Add_Child(std::move(levels));
      continue;
    }

    if (token.text == "." && (Get_Token(1).kind == TokenKind::Identifier ||
                              Get_Token(1).kind == TokenKind::Keyword ||
                              Get_Token(1).kind == TokenKind::Number)) {
      Read_Token();
      Token field = Read_Token();
      AstNode node("Lean.Term.Proj");
      node.span.begin = lhs.span.begin;
      node.span.end = field.span.end;
      lhs.role = "base";
      node.Add_Child(std::move(lhs));
      AstNode fieldNode("Lean.Name", "field");
      fieldNode.text = field.value.empty() ? field.text : field.value;
      node.Add_Child(std::move(fieldNode));
      lhs = std::move(node);
      continue;
    }

    if (token.text == ":" && minimumPrecedence <= 0) {
      Read_Token();
      AstNode type = Read_Term(0, stop);
      AstNode node("Lean.Term.Ascribe");
      lhs.role = "value";
      node.Add_Child(std::move(lhs));
      if (!type.Test_Empty()) {
        type.role = "type";
        node.Add_Child(std::move(type));
      }
      Complete_Node(node, before);
      lhs = std::move(node);
      continue;
    }

    if (token.kind == TokenKind::Symbol) {
      if (token.text == "=>" || token.text == ":=" || token.text == "|" || token.text == ";" ||
          token.text == "," || token.text == "}" || token.text == ")" || token.text == "]" ||
          token.text == "|" || token.text == "\xE2\x9F\xA9" || token.text == "\xE2\xA6\x84" ||
          token.text == "\xE2\x9F\xAB" || token.text == "\xE2\x80\xBA" ||
          token.text == "." || token.text == "@" || token.text == "#" || token.text == "`" ||
          token.text == "``" || token.text == "\xE2\x86\x90" || token.text == "<-") {
        break;
      }
      if (!known) {
        if (Test_SpecialSymbol(token.text) || Test_CloseBracket(token.text) || token.text == "(" ||
            token.text == "[" || token.text == "{" || token.text == "\xE2\x9F\xA8" ||
            token.text == "\xE2\xA6\x83" || token.text == "\xE2\x9F\xAA" ||
            token.text == "\xE2\x80\xB9") {
          break;
        }
        info.precedence = 50;
        info.associativity = Associativity::Left;
        info.arity = 2;
        known = true;
      }
    }

    if (known && info.arity == 2) {
      if (info.precedence < minimumPrecedence) break;
      Read_Token();
      int rhsMinimum = info.precedence + 1;
      if (info.associativity == Associativity::Right) rhsMinimum = info.precedence;
      AstNode rhs = Read_Term(rhsMinimum, stop);
      if (rhs.Test_Empty()) {
        // A dangling operator is usually a suffix (`Type*`, `Rˣ`, `Kf ..`).
        // Rewind and consume it so valid Lean never turns into an error.
        position_ = before;
        const Token& next = Get_Token(1);
        OperatorInfo nextInfo;
        const bool suffixLike = Test_ExpressionEnd(next) ||
                                next.kind == TokenKind::EndOfFile ||
                                next.kind == TokenKind::Keyword ||
                                Find_Operator(next.text, nextInfo) ||
                                Test_OpenBracket(next.text) || Test_CloseBracket(next.text);
        if (suffixLike && token.text != "|" && !Test_OpenBracket(token.text) &&
            !Test_CloseBracket(token.text)) {
          Read_Token();
          if (token.text == "*") {
            lhs.Set_Attribute("universeWildcard", "true");
          } else {
            lhs.Set_Attribute("suffix", token.text);
          }
          continue;
        }
        break;
      }
      AstNode node("Lean.Term.Op");
      node.text = token.text;
      node.Set_Attribute("fixity", "infix");
      node.Set_Attribute("precedence", std::to_string(info.precedence));
      node.Set_Attribute("associativity", info.associativity == Associativity::Left ? "left"
                                    : info.associativity == Associativity::Right ? "right"
                                                                                 : "none");
      lhs.role = "lhs";
      node.Add_Child(std::move(lhs));
      if (!rhs.Test_Empty()) {
        rhs.role = "rhs";
        node.Add_Child(std::move(rhs));
      }
      Complete_Node(node, before);
      lhs = std::move(node);
      continue;
    }

    if (position_ == before) break;
    break;
  }
  return lhs;
}

AstNode Parser::Read_Prefix(const Stop& stop) {
  const Token token = Get_Token();
  OperatorInfo prefixInfo;
  if (Find_Operator(token.text, prefixInfo) && prefixInfo.arity == 1 &&
      !(token.text == "?" && Get_Token(1).kind == TokenKind::Identifier)) {
    std::size_t start = position_;
    Read_Token();
    AstNode operand = Read_Term(prefixInfo.precedence, stop);
    AstNode node("Lean.Term.Op");
    node.text = token.text;
    node.Set_Attribute("fixity", "prefix");
    node.Set_Attribute("precedence", std::to_string(prefixInfo.precedence));
    if (!operand.Test_Empty()) {
      operand.role = "operand";
      node.Add_Child(std::move(operand));
    }
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "-" || token.text == "!" || token.text == "\xC2\xAC" || token.text == "~" ||
      token.text == "+") {
    std::size_t start = position_;
    Read_Token();
    AstNode operand = Read_Term(80, stop);
    AstNode node("Lean.Term.Op");
    node.text = token.text;
    node.Set_Attribute("fixity", "prefix");
    node.Set_Attribute("precedence", "80");
    if (!operand.Test_Empty()) {
      operand.role = "operand";
      node.Add_Child(std::move(operand));
    }
    Complete_Node(node, start);
    return node;
  }
  return Read_Atom(stop);
}

AstNode Parser::Read_Atom(const Stop& stop) {
  const Token token = Get_Token();
  std::size_t start = position_;

  if (token.kind == TokenKind::Identifier) {
    if (token.text == "_") {
      Read_Token();
      AstNode node("Lean.Term.Hole");
      node.text = "_";
      Complete_Node(node, start);
      return node;
    }
    // `PSigma.mk` is a dotted name, not the Σ binder construct.
    if (token.text == "\xCE\xA3" || token.text == "\xCE\xA3'" ||
        (token.text == "PSigma" && !Test_Token(".", 1))) {
      return Read_Sigma(stop);
    }
    if (token.text == "bif" && !Test_Token(".", 1)) {
      return Read_If(stop);  // boolean if-then-else
    }
    // `letI` is a local instance let, parsed like `let` (with `;`/`in` body).
    if (token.text == "letI") {
      return Read_Let(stop);
    }
    // `𝔼 k : T, body` is expectation notation with binder syntax.
    if (token.text == "\xF0\x9D\x94\xBC" &&
        (Get_Token(1).kind == TokenKind::Identifier || Test_Token("(", 1) ||
         Test_Token("{", 1) || Test_Token("_", 1))) {
      return Read_Forall(stop, false);
    }
    if (token.text == "nomatch") {
      Read_Token();
      AstNode node("Lean.Term.NoMatch");
      AstNode value = Read_Term(0, stop);
      if (!value.Test_Empty()) {
        value.role = "value";
        node.Add_Child(std::move(value));
      }
      Complete_Node(node, start);
      return node;
    }
    return Read_NameTerm();
  }

  if (token.kind == TokenKind::Keyword) {
    if (token.text == "fun" || token.text == "\xCE\xBB") return Read_Function(stop);
    if (token.text == "let") return Read_Let(stop);
    if (token.text == "if") return Read_If(stop);
    if (token.text == "match") return Read_Match(stop);
    if (token.text == "do") return Read_Do(stop);
    if (token.text == "by") return Read_By(stop);
    if (token.text == "open") {
      std::size_t openStart = position_;
      Read_Token();
      while (!Test_End() && !Test_Token("in") && !Get_Token().lineBreakBefore) Read_Token();
      Read_TokenIf("in");
      AstNode node("Lean.Term.OpenIn");
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
      Complete_Node(node, openStart);
      return node;
    }
    if (token.text == "set_option") {
      std::size_t optionStart = position_;
      Read_Token();
      while (!Test_End() && !Test_Token("in") && !Get_Token().lineBreakBefore) Read_Token();
      Read_TokenIf("in");
      AstNode node("Lean.Term.SetOptionIn");
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
      Complete_Node(node, optionStart);
      return node;
    }
    if (token.text == "have") return Read_Have(stop, true);
    if (token.text == "show") return Read_Show(stop, true);
    if (token.text == "suffices") return Read_Suffices(stop, true);
    if (token.text == "calc") return Read_Calc(stop);
    if (token.text == "forall" || token.text == "\xCE\xA0") return Read_Forall(stop, false);
    if (token.text == "exists") return Read_Forall(stop, true);
    return {};
  }

  if (token.kind == TokenKind::Number || token.kind == TokenKind::String ||
      token.kind == TokenKind::Character) {
    Read_Token();
    AstNode node("Lean.Term.Literal");
    node.text = token.text;
    node.Set_Attribute("literalKind", Get_LiteralKind(token));
    node.Set_Attribute("value", token.value);
    if (token.interpolated) {
      node.kind = "Lean.Term.InterpolatedString";
      node.Set_Attribute("interpolated", "true");
      for (const auto& hole : token.holes) {
        AstNode holeNode("Lean.Term.InterpolationHole", "hole");
        holeNode.text = hole;
        node.Add_Child(std::move(holeNode));
      }
    }
    if (token.raw) node.Set_Attribute("raw", "true");
    Complete_Node(node, start);
    return node;
  }

  if (token.kind != TokenKind::Symbol) return {};

  if (token.text == "." && (Get_Token(1).kind == TokenKind::Identifier ||
                            Get_Token(1).kind == TokenKind::Keyword ||
                            Get_Token(1).kind == TokenKind::Number)) {
    return Read_DotName("Lean.Term.Name", "name");
  }
  if (token.text == "|" || token.text == "\xE2\x80\x96") return Read_AbsoluteValue(stop);
  if (Test_BigOperatorSymbol(token.text)) return Read_BigOperator(token.text, stop);
  if (token.text == "'" && Get_Token(1).kind == TokenKind::Identifier) {
    Read_Token();
    AstNode name = Read_NameNode("name");
    AstNode node("Lean.Term.Name");
    node.text = "'" + name.text;
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "(") return Read_Parenthesized(stop);
  if (token.text == "{") return Read_Brace(stop);
  if (token.text == "[") return Read_ListLiteral(stop, false);
  if (token.text == "\xE2\x9F\xA8") return Read_AnonymousConstructor(stop);
  if (token.text == "\xE2\x80\xB9") {
    // Goal-quotation sugar `‹term›`.
    Read_Token();
    AstNode node("Lean.Term.Quote");
    Stop quoteStop;
    quoteStop.terminators = {"\xE2\x80\xBA"};
    AstNode value = Read_Term(0, quoteStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Read_TokenIf("\xE2\x80\xBA");
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "\xE2\x81\x85" || token.text == "\xE2\xA6\x83" ||
      token.text == "\xE2\x9F\xAA") {
    return Read_BracketPair(stop);  // ⁅ ... ⁆, ⦃ ... ⦄, ⟪ ... ⟫
  }
  if (token.text.compare(0, 3, "\xE2\x88\x80") == 0) {
    return Read_Forall(stop, false);  // ∀ / ∀ᶠ / ∀ᵉ
  }
  if (token.text.compare(0, 3, "\xE2\x88\x83") == 0) {
    return Read_Forall(stop, true);   // ∃ / ∃ᶠ / ∃!
  }

  if (token.text == "@") {
    Read_Token();
    AstNode inner = Read_Term(90, stop);
    AstNode node("Lean.Term.Explicit");
    node.Set_Attribute("explicit", "true");
    if (!inner.Test_Empty()) {
      inner.role = "inner";
      node.Add_Child(std::move(inner));
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "#" && Test_Token("{", 1)) {
    Read_Token();  // '#'
    AstNode node("Lean.Term.Cardinality");
    AstNode value = Read_CollectionBrace(stop);
    value.role = "value";
    node.Add_Child(std::move(value));
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "#" && Test_Token("[", 1)) {
    Read_Token();
    return Read_ListLiteral(stop, true);
  }

  if (token.text == "#") {
    Read_Token();
    AstNode node("Lean.Term.Cardinality");
    AstNode value = Read_Term(90, stop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "?") return Read_Hole();
  if (token.text == "`" || token.text == "``") return Read_Quotation(stop);

  if (token.text == "$") {
    Read_Token();
    AstNode node("Lean.Term.Antiquot");
    if (Get_Token().kind == TokenKind::Identifier) {
      node.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
      Read_Token();
    } else {
      AstNode inner = Read_Atom(stop);
      if (!inner.Test_Empty()) {
        inner.role = "inner";
        node.Add_Child(std::move(inner));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "\xC2\xB7") {  // ·
    Read_Token();
    AstNode node("Lean.Term.Placeholder");
    node.text = token.text;
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "..") {
    Read_Token();
    AstNode node("Lean.Term.Ellipsis");
    node.text = "..";
    Complete_Node(node, start);
    return node;
  }

  if (token.text == ".") {
    Read_Token();
    AstNode node("Lean.Term.Name");
    node.text = ".";
    if (Get_Token().kind == TokenKind::Identifier || Get_Token().kind == TokenKind::Number) {
      node.text += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
      Read_Token();
    }
    Complete_Node(node, start);
    return node;
  }

  if (!Test_SpecialSymbol(token.text) && !Test_CloseBracket(token.text) && !Test_OpenBracket(token.text)) {
    // Nullary constants such as ⊥, ⊤, ∅, ∞ and custom symbols.
    Read_Token();
    AstNode node("Lean.Term.Symbol");
    node.text = token.text;
    Complete_Node(node, start);
    return node;
  }

  return {};
}

AstNode Parser::Read_NameTerm() {
  std::size_t start = position_;
  Token first = Read_Token();
  std::string firstText = first.value.empty() ? first.text : first.value;
  std::vector<std::string> components;
  while (Test_Token(".") && (Get_Token(1).kind == TokenKind::Identifier ||
                             Get_Token(1).kind == TokenKind::Keyword ||
                             Get_Token(1).kind == TokenKind::Number)) {
    Read_Token();
    Token part = Read_Token();
    components.push_back(part.value.empty() ? part.text : part.value);
  }

  if (first.text == "sorry" || first.text == "admit") {
    AstNode node("Lean.Term.Sorry");
    node.text = first.text;
    Complete_Node(node, start);
    return node;
  }
  if (first.text == "_root_" || components.empty()) {
    AstNode node("Lean.Term.Name");
    node.text = firstText;
    for (const auto& component : components) {
      node.text.push_back('.');
      node.text += component;
    }
    if (!components.empty()) node.Set_Attribute("qualified", "true");
    Complete_Node(node, start);
    return node;
  }

  const bool qualified = !firstText.empty() && std::isupper(static_cast<unsigned char>(firstText[0]));
  if (qualified || firstText == "_root_") {
    AstNode node("Lean.Term.Name");
    node.text = firstText;
    for (const auto& component : components) {
      node.text.push_back('.');
      node.text += component;
    }
    node.Set_Attribute("qualified", "true");
    Complete_Node(node, start);
    return node;
  }

  AstNode base("Lean.Term.Name");
  base.text = firstText;
  base.span.begin = first.span.begin;
  base.span.end = first.span.end;
  for (const auto& component : components) {
    AstNode projection("Lean.Term.Proj");
    base.role = "base";
    projection.Add_Child(std::move(base));
    AstNode field("Lean.Name", "field");
    field.text = component;
    projection.Add_Child(std::move(field));
    base = std::move(projection);
  }
  Complete_Node(base, start);
  return base;
}

AstNode Parser::Read_DotName(const std::string& kind, const std::string& role) {
  std::size_t start = position_;
  Read_Token();  // '.'
  AstNode node(kind, role);
  node.text = ".";
  while (Get_Token().kind == TokenKind::Identifier || Get_Token().kind == TokenKind::Keyword ||
         Get_Token().kind == TokenKind::Number) {
    node.text += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
    Read_Token();
    if (Test_Token(".") && (Get_Token(1).kind == TokenKind::Identifier ||
                            Get_Token(1).kind == TokenKind::Keyword ||
                            Get_Token(1).kind == TokenKind::Number)) {
      Read_Token();
      node.text.push_back('.');
      continue;
    }
    break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_UniverseLevels() {
  std::size_t start = position_;
  AstNode node("Lean.UniverseLevels");
  if (!Read_TokenIf("{")) {
    Complete_Node(node, start);
    return node;
  }
  int depth = 1;
  while (!Test_End() && depth > 0) {
    Token token = Read_Token();
    node.text += token.text;
    if (token.text == "{") {
      ++depth;
    } else if (token.text == "}") {
      --depth;
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_AbsoluteValue(const Stop& stop) {
  std::size_t start = position_;
  const std::string close = Get_Token().text;
  Read_Token();
  AstNode node("Lean.Term.Absolute");
  node.text = close;
  Stop inner;
  inner.terminators = {close};
  AstNode value = Read_Term(0, inner);
  if (!value.Test_Empty()) {
    value.role = "value";
    node.Add_Child(std::move(value));
  }
  Read_TokenIf(close);
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_Sigma(const Stop& stop) {
  std::size_t start = position_;
  AstNode node("Lean.Term.Sigma");
  node.text = Get_Token().text;
  Read_Token();  // Σ / Σ' / PSigma
  while (!Test_End() && !Test_Token(",") && !Test_Token("=>")) {
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier || Get_Token().text == "_") {
      AstNode binder = Read_BareBinder(true);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    break;
  }
  if (!Read_TokenIf(",") && !Read_TokenIf("=>")) {
    Write_Error(Get_Token(), "lean.parse.sigma", "expected ',' after Σ binders");
  }
  AstNode body = Read_Term(0, stop);
  if (!body.Test_Empty()) {
    body.role = "body";
    node.Add_Child(std::move(body));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_BigOperator(const std::string& symbol, const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // ∑ / ∏ / ⋃ ...
  AstNode node("Lean.Term.BigOp");
  node.text = symbol;
  const std::size_t afterOperator = position_;
  bool parsedBinder = false;
  while (!Test_End() && !Test_Token(",") && !Test_Token("=>")) {
    bool parsed = false;
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      parsed = true;
      parsedBinder = true;
    } else if (Get_Token().kind == TokenKind::Identifier || Get_Token().text == "_") {
      AstNode binder = Read_BareBinder(true);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      parsed = true;
      parsedBinder = true;
    } else if (Test_Token("\xE2\x9F\xA8")) {
      // Destructuring binder such as `∑ ⟨i, j⟩ : n × n, ...`.
      AstNode binder("Lean.Binder");
      binder.Set_Attribute("kind", "pattern");
      AstNode pattern = Read_AnonymousConstructor(stop);
      pattern.role = "pattern";
      binder.Add_Child(std::move(pattern));
      if (Read_TokenIf(":")) {
        Stop typeStop;
        typeStop.terminators = {",", "=>"};
        typeStop.allowInfixContinuation = true;
        AstNode type = Read_Term(0, typeStop);
        if (!type.Test_Empty()) {
          type.role = "type";
          binder.Add_Child(std::move(type));
        }
      }
      node.Add_Child(std::move(binder));
      parsed = true;
      parsedBinder = true;
    }
    if (!parsed) break;
    if (Test_Token("in")) {
      Read_Token();
      Stop collectionStop;
      collectionStop.terminators = {",", "with"};
      AstNode collection = Read_Term(0, collectionStop);
      if (!collection.Test_Empty()) {
        collection.role = "set";
        node.Add_Child(std::move(collection));
      }
    }
    if (Test_Token("with")) {
      Read_Token();
      Stop predicateStop;
      predicateStop.terminators = {","};
      AstNode predicate = Read_Term(0, predicateStop);
      if (!predicate.Test_Empty()) {
        predicate.role = "filter";
        node.Add_Child(std::move(predicate));
      }
    }
  }
  // Notation such as `∏ᶜ A` has no binder comma; the parsed "binders" were
  // really the argument.  Rewind so it is read as the body instead of
  // reporting a missing comma.
  if (parsedBinder && !Test_End() && !Test_Token(",") && !Test_Token("=>")) {
    position_ = afterOperator;
    while (!node.children.empty()) node.children.pop_back();
  }
  Read_TokenIf(",");  // optional separator; `∏ᶜ A` has none
  Read_TokenIf("=>");
  AstNode body = Read_Term(0, stop);
  if (!body.Test_Empty()) {
    body.role = "body";
    node.Add_Child(std::move(body));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Parenthesized(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // '('
  if (Read_TokenIf(")")) {
    AstNode node("Lean.Term.Unit");
    Complete_Node(node, start);
    return node;
  }

  // Named argument / configuration, e.g. `(n := 3)` or `(disch := ...)`.
  if (Get_Token().kind == TokenKind::Identifier && Test_Token(":=", 1)) {
    AstNode node("Lean.Term.NamedArg");
    node.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
    Read_Token();
    Read_Token();  // ':='
    Stop valueStop;
    valueStop.terminators = {")"};
    AstNode value = Read_Term(0, valueStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Read_RequiredToken(")", "lean.parse.named-argument", "expected ')' after a named argument");
    Complete_Node(node, start);
    return node;
  }

  Stop inner;
  inner.terminators = {",", ")", ":", "=>"};
  AstNode first = Read_Term(0, inner);

  if (Read_TokenIf(":")) {
    Stop typeStop;
    typeStop.terminators = {")", ":="};
    AstNode type = Read_Term(0, typeStop);
    AstNode node("Lean.Term.Ascribe");
    if (!first.Test_Empty()) {
      first.role = "value";
      node.Add_Child(std::move(first));
    }
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
    // Binder-with-default shape such as `(x : T := default)`.
    if (Read_TokenIf(":=")) {
      Stop defaultStop;
      defaultStop.terminators = {")"};
      AstNode defaultValue = Read_Term(0, defaultStop);
      if (!defaultValue.Test_Empty()) {
        defaultValue.role = "default";
        node.Add_Child(std::move(defaultValue));
      }
    }
    Read_RequiredToken(")", "lean.parse.paren", "expected ')' after a type ascription");
    Complete_Node(node, start);
    return node;
  }

  if (Read_TokenIf(",")) {
    AstNode node("Lean.Term.Tuple");
    if (!first.Test_Empty()) {
      first.role = "item";
      node.Add_Child(std::move(first));
    }
    while (!Test_End() && !Test_Token(")")) {
      Stop itemStop;
      itemStop.terminators = {",", ")"};
      AstNode item = Read_Term(0, itemStop);
      if (!item.Test_Empty()) {
        item.role = "item";
        node.Add_Child(std::move(item));
      }
      if (!Read_TokenIf(",")) break;
    }
    Read_RequiredToken(")", "lean.parse.tuple", "expected ')' at the end of a tuple");
    Complete_Node(node, start);
    return node;
  }

  Read_RequiredToken(")", "lean.parse.paren", "expected ')'");
  if (first.Test_Empty()) {
    AstNode node("Lean.Term.Paren");
    Complete_Node(node, start);
    return node;
  }
  first.kind = first.kind.empty() ? "Lean.Term.Paren" : first.kind;
  if (start < tokens_.size()) first.span.begin = tokens_[start].span.begin;
  if (position_ > start) first.span.end = tokens_[position_ - 1].span.end;
  (void)stop;
  return first;
}

AstNode Parser::Read_Argument(const Stop& stop) {
  if (Test_Token("(") && Get_Token(1).kind == TokenKind::Identifier && Test_Token(":=", 2)) {
    return Read_NamedArgument(stop);
  }
  if (Test_Token("{")) return Read_Brace(stop);
  if (Test_Token("[")) return Read_ListLiteral(stop, false);
  if (Test_Token("\xE2\xA6\x83")) return Read_ImplicitArgument(stop, true);
  return Read_Atom(stop);
}

AstNode Parser::Read_NamedArgument(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // '('
  AstNode node("Lean.Term.NamedArg");
  node.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
  Read_Token();
  Read_RequiredToken(":=", "lean.parse.named-argument", "expected ':=' in a named argument");
  Stop inner;
  inner.terminators = {")"};
  AstNode value = Read_Term(0, inner);
  if (!value.Test_Empty()) {
    value.role = "value";
    node.Add_Child(std::move(value));
  }
  Read_RequiredToken(")", "lean.parse.named-argument", "expected ')' after a named argument");
  Complete_Node(node, start);
  (void)stop;
  return node;
}

bool Parser::Test_BraceField() const {
  if (!Test_Token("{")) return false;
  int depth = 0;
  for (std::size_t index = position_; index < tokens_.size(); ++index) {
    const std::string& text = tokens_[index].text;
    if (text == "{") {
      ++depth;
      continue;
    }
    if (text == "}") {
      --depth;
      if (depth == 0) return false;
      continue;
    }
    if (depth == 1 && (text == ":=" || text == "..")) return true;
  }
  return false;
}

AstNode Parser::Read_Brace(const Stop& stop) {
  if (Test_Token("{") && Test_Token("}", 1)) {
    std::size_t start = position_;
    Read_Token();
    Read_Token();
    AstNode node("Lean.Term.StructInstance");
    Complete_Node(node, start);
    return node;
  }

  // Distinguish `{x | p}` / `{a, b}` from implicit arguments and structure
  // instances by scanning the top level of the brace group.
  int depth = 1;
  bool hasPipe = false;
  bool hasComma = false;
  bool hasColon = false;
  bool hasWith = false;
  bool seenAssign = false;
  for (std::size_t index = position_ + 1; index < tokens_.size(); ++index) {
    const std::string& text = tokens_[index].text;
    if (Test_OpenBracket(text)) {
      ++depth;
      continue;
    }
    if (Test_CloseBracket(text)) {
      --depth;
      if (depth == 0) break;
      continue;
    }
    if (depth == 1) {
      if (text == "|") {
        hasPipe = true;
      } else if (text == ",") {
        hasComma = true;
      } else if (text == ":=") {
        // A `with` after the first field assignment belongs to a `match`,
        // `rcases`, etc. inside a field value, not to a structure update.
        seenAssign = true;
        hasColon = true;
      } else if (text == "with") {
        if (!seenAssign) hasWith = true;
      } else if (text == ":") {
        hasColon = true;
      }
    }
  }
  const TokenKind firstKind =
      position_ + 1 < tokens_.size() ? tokens_[position_ + 1].kind : TokenKind::EndOfFile;
  const std::string firstText =
      position_ + 1 < tokens_.size() ? tokens_[position_ + 1].text : std::string();
  // A brace group that starts with a big operator (e.g. `{∏ j with ty j < e, .X j}`)
  // is a collection, never a structure instance/update even though it contains `with`.
  if (Test_BigOperatorSymbol(firstText) ||
      (!Test_BraceField() && !hasWith &&
       (hasPipe || (hasComma && !hasColon) || (!hasColon && firstKind != TokenKind::Identifier)))) {
    return Read_CollectionBrace(stop);
  }

  if (Test_BraceField() || hasWith) {
    std::size_t start = position_;
    Read_Token();  // '{'
    AstNode node("Lean.Term.StructInstance");
    if (hasWith) {
      node.kind = "Lean.Term.StructUpdate";
      // Several base terms may be listed before `with`, e.g.
      // `{ A .., B .. with field := ... }`.
      while (!Test_End() && !Test_Token("with")) {
        Stop baseStop;
        baseStop.terminators = {",", "with"};
        AstNode base = Read_Term(0, baseStop);
        if (base.Test_Empty()) {
          Read_Token();
          break;
        }
        base.role = "base";
        node.Add_Child(std::move(base));
        if (!Read_TokenIf(",")) break;
      }
      Read_RequiredToken("with", "lean.parse.struct-update", "expected 'with' in a structure update");
    }
    while (!Test_End() && !Test_Token("}")) {
      if (Read_TokenIf(",")) continue;
      if (Test_Token("..")) {
        Read_Token();
        Stop inner;
        inner.terminators = {",", "}"};
        AstNode base = Read_Term(0, inner);
        if (!base.Test_Empty()) {
          base.role = "extends";
          node.Add_Child(std::move(base));
        }
        continue;
      }
      if (Get_Token().kind == TokenKind::Identifier &&
          (Test_Token(":=", 1) || Test_Token(",", 1) || Test_Token("}", 1))) {
        AstNode field("Lean.Term.StructField", "field");
        field.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
        Read_Token();
        if (Read_TokenIf(":=")) {
          Stop inner;
          inner.terminators = {",", "}"};
          AstNode value = Read_Term(0, inner);
          if (!value.Test_Empty()) {
            value.role = "value";
            field.Add_Child(std::move(value));
          }
        } else {
          field.Set_Attribute("shorthand", "true");
        }
        node.Add_Child(std::move(field));
        continue;
      }
      Stop inner;
      inner.terminators = {",", "}"};
      AstNode value = Read_Term(0, inner);
      if (!value.Test_Empty()) {
        value.role = "field";
        node.Add_Child(std::move(value));
      } else {
        Read_Token();
      }
    }
    Read_RequiredToken("}", "lean.parse.struct-instance", "expected '}' at the end of a structure instance");
    Complete_Node(node, start);
    return node;
  }
  return Read_ImplicitArgument(stop, false);
}

AstNode Parser::Read_CollectionBrace(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // '{'
  AstNode node("Lean.Term.Collection");
  bool builder = false;
  while (!Test_End() && !Test_Token("}")) {
    if (Read_TokenIf(",")) continue;
    if (Read_TokenIf("|")) {
      node.kind = "Lean.Term.SetBuilder";
      builder = true;
      node.Set_Attribute("builder", "true");
      continue;
    }
    Stop inner;
    inner.terminators = {",", "}", "|"};
    AstNode item = Read_Term(0, inner);
    if (item.Test_Empty()) {
      Read_Token();
      continue;
    }
    item.role = builder ? "predicate" : "item";
    node.Add_Child(std::move(item));
  }
  Read_RequiredToken("}", "lean.parse.collection", "expected '}' at the end of a collection");
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_ImplicitArgument(const Stop& stop, bool strict) {
  std::size_t start = position_;
  const std::string close = strict ? "\xE2\xA6\x84" : "}";
  Read_Token();
  AstNode node("Lean.Term.ImplicitArg");
  node.Set_Attribute("strict", strict ? "true" : "false");
  while (!Test_End() && !Test_Token(close)) {
    if (Read_TokenIf(",")) continue;
    Stop inner;
    inner.terminators = {",", close};
    AstNode item = Read_Term(0, inner);
    if (!item.Test_Empty()) {
      item.role = "item";
      node.Add_Child(std::move(item));
    } else {
      break;
    }
  }
  Read_RequiredToken(close, "lean.parse.implicit-argument", "expected '" + close + "' in an implicit argument");
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_ListLiteral(const Stop& stop, bool arrayLiteral) {
  std::size_t start = position_;
  if (arrayLiteral) Read_Token();  // '#'
  Read_Token();                    // '['
  AstNode node(arrayLiteral ? "Lean.Term.ArrayLit" : "Lean.Term.ListLit");
  while (!Test_End() && !Test_Token("]")) {
    if (Read_TokenIf(",")) continue;
    if (Test_Token("]")) break;
    if (Test_Token("\xE2\x86\x90") || Test_Token("<-")) {
      Read_Token();
      node.Set_Attribute("hasBackward", "true");
    }
    Stop inner;
    inner.terminators = {",", "]", ":"};
    AstNode item = Read_Term(0, inner);
    if (item.Test_Empty()) {
      Read_Token();
      continue;
    }
    if (Read_TokenIf(":")) {
      Stop endStop;
      endStop.terminators = {",", "]"};
      AstNode end = Read_Term(0, endStop);
      AstNode range("Lean.Term.Range", "item");
      item.role = "start";
      range.Add_Child(std::move(item));
      if (!end.Test_Empty()) {
        end.role = "end";
        range.Add_Child(std::move(end));
      }
      node.Add_Child(std::move(range));
    } else {
      item.role = "item";
      node.Add_Child(std::move(item));
    }
  }
  Read_RequiredToken("]", "lean.parse.list", "expected ']' at the end of a list literal");
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_AnonymousConstructor(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // '⟨'
  AstNode node("Lean.Term.Anonymous");
  std::size_t consumed = 0;
  while (!Test_End() && !Test_Token("\xE2\x9F\xA9") && consumed < 4096) {
    if (Read_TokenIf(",")) continue;
    std::size_t before = position_;
    Stop inner;
    inner.terminators = {",", "\xE2\x9F\xA9"};
    AstNode item = Read_Term(0, inner);
    if (!item.Test_Empty()) {
      item.role = "item";
      node.Add_Child(std::move(item));
    }
    if (position_ == before) Read_Token();
    ++consumed;
  }
  Read_RequiredToken("\xE2\x9F\xA9", "lean.parse.anonymous", "expected '⟩' at the end of an anonymous constructor");
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_BracketPair(const Stop& stop) {
  std::size_t start = position_;
  const std::string open = Get_Token().text;
  std::string close = ")";
  if (open == "\xE2\x81\x85") close = "\xE2\x81\x86";  // ⁅ ⁆
  else if (open == "\xE2\xA6\x83") close = "\xE2\xA6\x84";  // ⦃ ⦄
  else if (open == "\xE2\x9F\xAA") close = "\xE2\x9F\xAB";  // ⟪ ⟫
  Read_Token();
  AstNode node("Lean.Term.BracketPair");
  node.text = open;
  std::size_t consumed = 0;
  while (!Test_End() && !Test_Token(close) && consumed < 4096) {
    if (Read_TokenIf(",") || Read_TokenIf("|")) continue;
    std::size_t before = position_;
    Stop inner;
    inner.terminators = {",", "|", close};
    AstNode item = Read_Term(0, inner);
    if (!item.Test_Empty()) {
      item.role = "item";
      node.Add_Child(std::move(item));
    }
    if (position_ == before) Read_Token();
    ++consumed;
  }
  Read_RequiredToken(close, "lean.parse.bracket", "expected a closing bracket");
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_Function(const Stop& stop) {
  std::size_t start = position_;
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // fun / λ
  AstNode node("Lean.Term.Fun");
  if (Test_Token("|")) {
    node.Set_Attribute("equations", "true");
    while (Test_Token("|")) {
      std::size_t armStart = position_;
      Read_Token();
      AstNode arm("Lean.MatchArm");
      Stop patternStop;
      patternStop.terminators = {",", "=>", "\xE2\x86\xA6"};
      while (!Test_End() && !Test_Token("=>") && !Test_Token("\xE2\x86\xA6")) {
        AstNode pattern = Read_Pattern(0, patternStop);
        if (!pattern.Test_Empty()) {
          pattern.role = "pattern";
          arm.Add_Child(std::move(pattern));
        }
        if (!Read_TokenIf(",")) break;
      }
      if (Read_TokenIf("=>")) {
        Stop bodyStop = stop;
        bodyStop.terminators.push_back("|");
        if (bodyStop.minColumn == 0) {
          bodyStop.minColumn = column;
          bodyStop.inclusive = true;
        }
        AstNode body = Read_Term(0, bodyStop);
        if (!body.Test_Empty()) {
          body.role = "body";
          arm.Add_Child(std::move(body));
        }
      } else {
        Write_Error(Get_Token(), "lean.parse.fun", "expected '=>' in a function equation");
      }
      Complete_Node(arm, armStart);
      node.Add_Child(std::move(arm));
      if (!Test_Token("|")) break;
    }
    Complete_Node(node, start);
    return node;
  }

  while (!Test_End() && !Test_Token("=>") && !Test_Token("\xE2\x86\xA6") && !Test_Token("end")) {
    if (Test_Token(":")) break;
    // `fun [H : T] ↦ ...` is an instance-implicit binder, while `fun [a, b] ↦`
    // is a list pattern.  A top-level `:` decides the reading.
    if (Test_Token("[") && [&] {
          int depth = 0;
          for (std::size_t index = position_; index < tokens_.size(); ++index) {
            const std::string& text = tokens_[index].text;
            if (Test_OpenBracket(text)) {
              ++depth;
              continue;
            }
            if (Test_CloseBracket(text)) {
              --depth;
              if (depth == 0) break;
              continue;
            }
            if (depth == 1 && text == ":") return true;
          }
          return false;
        }()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Test_Token("\xE2\x9F\xA8") || Test_Token("[")) {
      Stop binderStop;
      binderStop.terminators = {",", "=>", "\xE2\x86\xA6", ":", "end"};
      AstNode binder = Read_Pattern(0, binderStop);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Test_Token("(")) {
      // Parenthesised binder may be a tuple, an ascription or a constructor
      // pattern such as `fun (And.intro f u) ↦ ...`.
      Stop patternStop;
      patternStop.terminators = {",", "=>", "\xE2\x86\xA6", ":", "end"};
      AstNode binder = Read_Pattern(0, patternStop);
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Number) {
      AstNode binder = Read_PatternAtom(stop);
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
  if (!Read_TokenIf("=>") && !Read_TokenIf("\xE2\x86\xA6")) {
    Write_Error(Get_Token(), "lean.parse.fun", "expected '=>' after function binders");
  }
  AstNode body = Read_Term(0, stop);
  if (!body.Test_Empty()) {
    body.role = "body";
    node.Add_Child(std::move(body));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Forall(const Stop& stop, bool exists) {
  std::size_t start = position_;
  Read_Token();  // forall / exists / ∀ / ∃ / Π
  AstNode node(exists ? "Lean.Term.Exists" : "Lean.Term.Forall");
  while (!Test_End() && !Test_Token(",") && !Test_Token("=>")) {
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
  if (!Test_End() && Test_Token("in")) {
    Read_Token();
    Stop filterStop = stop;
    filterStop.terminators.push_back(",");
    AstNode filter = Read_Term(0, filterStop);
    if (!filter.Test_Empty()) {
      filter.role = "filter";
      node.Add_Child(std::move(filter));
    }
  }
  // `∀ᵐ x ∂μ, P` carries a measure/filter term between the binders and the
  // comma.  Only the `in` form was handled above; accept any other trailing
  // term here without turning it into a parse error.
  if (!Test_End() && !Test_Token(",") && !Test_Token("=>") && !Test_Token("in")) {
    Stop measureStop = stop;
    measureStop.terminators.push_back(",");
    AstNode measure = Read_Term(0, measureStop);
    if (!measure.Test_Empty()) {
      measure.role = "filter";
      node.Add_Child(std::move(measure));
    }
  }
  if (!Read_TokenIf(",") && !Read_TokenIf("=>")) {
    Write_Error(Get_Token(), "lean.parse.quantifier", "expected ',' or '=>' after quantifier binders");
  }
  AstNode body = Read_Term(0, stop);
  if (!body.Test_Empty()) {
    body.role = "body";
    node.Add_Child(std::move(body));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Let(const Stop& stop) {
  std::size_t start = position_;
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // let
  AstNode node("Lean.Term.Let");
  if (Read_TokenIf("rec")) node.Set_Attribute("recursive", "true");

  AstNode target;
  if (Test_Token("(") || Test_Token("\xE2\x9F\xA8") || Test_Token("[")) {
    target = Read_Pattern(0, Stop{0, false, {":=", ":"}});
    target.role = "pattern";
  } else if (Get_Token().kind == TokenKind::Identifier) {
    target = Read_NameNode("name");
  } else if (!Test_Token(":") && !Test_Token(":=")) {
    Write_Error(Get_Token(), "lean.parse.let", "expected a name or pattern after 'let'");
  }
  if (!target.Test_Empty()) node.Add_Child(std::move(target));

  while (!Test_End()) {
    if (Test_Token(":") || Test_Token(":=") || Test_Token("end")) break;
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
    Stop typeStop;
    typeStop.terminators = {":="};
    AstNode type = Read_Term(0, typeStop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }
  if (Read_TokenIf(":=") || Read_TokenIf("\xE2\x86\x90") || Read_TokenIf("<-")) {
    Stop valueStop;
    valueStop.minColumn = column;
    valueStop.inclusive = true;
    valueStop.terminators = {";", "in"};
    AstNode value = Read_Term(0, valueStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    } else {
      Write_Error(Get_Token(), "lean.parse.let", "expected an expression after ':=' in a let binding");
    }
  } else {
    Write_Error(Get_Token(), "lean.parse.let", "expected ':=' in a let expression");
  }

  if (Read_TokenIf(";") || Read_TokenIf("in")) {
    AstNode body = Read_Term(0, stop);
    if (!body.Test_Empty()) {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
  } else if (!Test_TextTerminator(stop) && !Test_End() && !Test_Token("end") &&
             !Test_CommandStart(Get_Token())) {
    // `let x := e` may omit `in`; the following term (even on a dedented
    // line) is then the body.
    AstNode body = Read_Term(0, stop);
    if (!body.Test_Empty()) {
      body.role = "body";
      node.Add_Child(std::move(body));
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_If(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // if
  AstNode node("Lean.Term.If");

  if (Read_TokenIf("let")) {
    node.Set_Attribute("ifLet", "true");
    Stop patternStop;
    patternStop.terminators = {":="};
    AstNode pattern = Read_Pattern(0, patternStop);
    if (!pattern.Test_Empty()) {
      pattern.role = "pattern";
      node.Add_Child(std::move(pattern));
    }
    Read_RequiredToken(":=", "lean.parse.if", "expected ':=' after 'if let'");
    Stop scrutineeStop;
    scrutineeStop.terminators = {"then"};
    AstNode scrutinee = Read_Term(0, scrutineeStop);
    if (!scrutinee.Test_Empty()) {
      scrutinee.role = "scrutinee";
      node.Add_Child(std::move(scrutinee));
    }
  } else {
    if (Get_Token().kind == TokenKind::Identifier && Test_Token(":", 1)) {
      AstNode name = Read_NameNode("name");
      node.Add_Child(std::move(name));
      Read_Token();  // ':'
    }
    Stop conditionStop;
    conditionStop.terminators = {"then"};
    AstNode condition = Read_Term(0, conditionStop);
    if (!condition.Test_Empty()) {
      condition.role = "condition";
      node.Add_Child(std::move(condition));
    }
  }

  Read_RequiredToken("then", "lean.parse.if", "expected 'then' in an if expression");
  Stop thenStop;
  thenStop.terminators = {"else"};
  AstNode thenBranch = Read_Term(0, thenStop);
  if (!thenBranch.Test_Empty()) {
    thenBranch.role = "then";
    node.Add_Child(std::move(thenBranch));
  }
  Read_RequiredToken("else", "lean.parse.if", "expected 'else' in an if expression");
  AstNode elseBranch = Read_Term(0, stop);
  if (!elseBranch.Test_Empty()) {
    elseBranch.role = "else";
    node.Add_Child(std::move(elseBranch));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Match(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // match
  AstNode node("Lean.Term.Match");
  if (Get_Token().kind == TokenKind::Identifier && Test_Token(":", 1)) {
    node.Add_Child(Read_NameNode("name"));
    Read_Token();
  }
  while (!Test_End() && !Test_Token("with")) {
    // Scrutinees may continue on following lines that are less indented than
    // the `match` keyword itself, so only the explicit `with` ends the list.
    Stop scrutineeStop;
    scrutineeStop.terminators = {",", "with"};
    AstNode scrutinee = Read_Term(0, scrutineeStop);
    if (scrutinee.Test_Empty()) break;
    scrutinee.role = "scrutinee";
    node.Add_Child(std::move(scrutinee));
    if (!Read_TokenIf(",")) break;
  }
  Read_RequiredToken("with", "lean.parse.match", "expected 'with' in a match expression");
  const int armColumn = Get_TokenColumn(Get_Token());
  AstNode arms = Read_MatchArm(armColumn, false, stop);
  node.Add_Child(std::move(arms));
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_MatchArm(int armColumn, bool doStyle, const Stop& outer) {
  AstNode container("Lean.MatchArms");
  while (Test_Token("|")) {
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < armColumn) break;
    std::size_t armStart = position_;
    Read_Token();  // '|'
    AstNode arm("Lean.MatchArm");
    Stop patternStop;
    patternStop.terminators = {",", "=>", "\xE2\x86\xA6"};
    while (!Test_End() && !Test_Token("=>") && !Test_Token("\xE2\x86\xA6")) {
      AstNode pattern = Read_Pattern(0, patternStop);
      if (!pattern.Test_Empty()) {
        pattern.role = "pattern";
        arm.Add_Child(std::move(pattern));
      }
      if (!Read_TokenIf(",")) break;
    }
    if (!Read_TokenIf("=>") && !Read_TokenIf("\xE2\x86\xA6")) {
      Write_Error(Get_Token(), "lean.parse.match-arm", "expected '=>' in a match arm");
      Complete_Node(arm, armStart);
      container.Add_Child(std::move(arm));
      break;
    }
    if (doStyle) {
      const int bodyColumn = Get_TokenColumn(Get_Token());
      AstNode body = Read_DoBlock(bodyColumn, {"|"});
      if (body.children.empty()) {
        Write_Error(Get_Token(), "lean.parse.match-arm", "expected a do block after '=>'");
      }
      body.role = "body";
      arm.Add_Child(std::move(body));
    } else {
      Stop bodyStop = outer;
      bodyStop.terminators.push_back("|");
      if (bodyStop.minColumn == 0) {
        bodyStop.minColumn = armColumn;
        bodyStop.inclusive = true;
      }
      AstNode body = Read_Term(0, bodyStop);
      if (body.Test_Empty()) {
        Write_Error(Get_Token(), "lean.parse.match-arm", "expected an expression after '=>'");
      } else {
        body.role = "body";
        arm.Add_Child(std::move(body));
      }
    }
    Complete_Node(arm, armStart);
    container.Add_Child(std::move(arm));
  }
  return container;
}

AstNode Parser::Read_Do(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // do
  AstNode node("Lean.Term.Do");
  const int blockColumn = Get_TokenColumn(Get_Token());
  while (!Test_End()) {
    if (Test_Stop(stop)) break;
    if (Test_Token("end") && static_cast<int>(Get_Token().span.begin.column) <= blockColumn) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
    std::size_t before = position_;
    AstNode statement = Read_DoStatement(blockColumn);
    if (!statement.Test_Empty()) {
      statement.role = "stmt";
      node.Add_Child(std::move(statement));
    }
    Read_TokenIf(";");
    if (position_ == before) {
      Write_Error(Get_Token(), "lean.parse.do", "unable to parse a do statement");
      Read_Token();
    }
    if (Test_Token("end") && static_cast<int>(Get_Token().span.begin.column) <= blockColumn) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_DoBlock(int blockColumn, const std::vector<std::string>& extraTerminators) {
  AstNode block("Lean.Do.Block");
  while (!Test_End()) {
    bool stop = false;
    for (const auto& terminator : extraTerminators) {
      if (Test_Token(terminator)) {
        stop = true;
        break;
      }
    }
    if (stop) break;
    if (Test_Token("end") && static_cast<int>(Get_Token().span.begin.column) <= blockColumn) break;
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) < blockColumn) break;
    std::size_t before = position_;
    AstNode statement = Read_DoStatement(blockColumn);
    if (!statement.Test_Empty()) {
      statement.role = "stmt";
      block.Add_Child(std::move(statement));
    }
    Read_TokenIf(";");
    if (position_ == before) break;
  }
  return block;
}

AstNode Parser::Read_DoStatement(int blockColumn) {
  std::size_t start = position_;
  const Token token = Get_Token();

  if (token.text == "let") {
    Read_Token();
    AstNode node("Lean.Do.Let");
    if (Read_TokenIf("mut")) node.Set_Attribute("mutable", "true");
    if (Read_TokenIf("rec")) node.Set_Attribute("recursive", "true");

    AstNode target;
    if (Test_Token("(") || Test_Token("\xE2\x9F\xA8") || Test_Token("[")) {
      target = Read_Pattern(0, Stop{0, false, {":=", "\xE2\x86\x90", "<-", ":"}});
      target.role = "pattern";
    } else if (Get_Token().kind == TokenKind::Identifier) {
      target = Read_NameNode("name");
    } else {
      Write_Error(Get_Token(), "lean.parse.do-let", "expected a name or pattern after 'let'");
    }
    if (!target.Test_Empty()) node.Add_Child(std::move(target));

    if (Read_TokenIf(":")) {
      Stop typeStop;
      typeStop.terminators = {":=", "\xE2\x86\x90", "<-", ";"};
      AstNode type = Read_Term(0, typeStop);
      if (!type.Test_Empty()) {
        type.role = "type";
        node.Add_Child(std::move(type));
      }
    }
    if (Read_TokenIf(":=") || Read_TokenIf("\xE2\x86\x90") || Read_TokenIf("<-")) {
      Stop valueStop;
      valueStop.minColumn = blockColumn;
      valueStop.inclusive = true;
      valueStop.terminators = {";", "else", "catch"};
      AstNode value = Read_Term(0, valueStop);
      if (!value.Test_Empty()) {
        value.role = "value";
        node.Add_Child(std::move(value));
      } else {
        Write_Error(Get_Token(), "lean.parse.do-let", "expected an expression in a do-let binding");
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "if") {
    Read_Token();
    AstNode node("Lean.Do.If");
    if (Read_TokenIf("let")) {
      node.Set_Attribute("ifLet", "true");
      AstNode pattern = Read_Pattern(0, Stop{0, false, {":="}});
      if (!pattern.Test_Empty()) {
        pattern.role = "pattern";
        node.Add_Child(std::move(pattern));
      }
      Read_RequiredToken(":=", "lean.parse.do-if", "expected ':=' after 'if let'");
      Stop scrutineeStop;
      scrutineeStop.terminators = {"then"};
      AstNode scrutinee = Read_Term(0, scrutineeStop);
      if (!scrutinee.Test_Empty()) {
        scrutinee.role = "scrutinee";
        node.Add_Child(std::move(scrutinee));
      }
    } else {
      if (Get_Token().kind == TokenKind::Identifier && Test_Token(":", 1)) {
        node.Add_Child(Read_NameNode("name"));
        Read_Token();  // ':'
      }
      Stop conditionStop;
      conditionStop.terminators = {"then"};
      AstNode condition = Read_Term(0, conditionStop);
      if (!condition.Test_Empty()) {
        condition.role = "condition";
        node.Add_Child(std::move(condition));
      }
    }
    Read_RequiredToken("then", "lean.parse.do-if", "expected 'then' in a do-if statement");
    AstNode thenBlock = Read_DoBlock(Get_TokenColumn(Get_Token()), {"else"});
    thenBlock.role = "then";
    node.Add_Child(std::move(thenBlock));
    if (Read_TokenIf("else")) {
      if (Test_Token("if")) {
        AstNode elseIf = Read_DoStatement(blockColumn);
        elseIf.role = "else";
        node.Add_Child(std::move(elseIf));
      } else {
        AstNode elseBlock = Read_DoBlock(Get_TokenColumn(Get_Token()), {});
        elseBlock.role = "else";
        node.Add_Child(std::move(elseBlock));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "match") {
    Read_Token();
    AstNode node("Lean.Do.Match");
    if (Get_Token().kind == TokenKind::Identifier && Test_Token(":", 1)) {
      node.Add_Child(Read_NameNode("name"));
      Read_Token();  // ':'
    }
    while (!Test_End() && !Test_Token("with")) {
      Stop scrutineeStop;
      scrutineeStop.terminators = {",", "with"};
      AstNode scrutinee = Read_Term(0, scrutineeStop);
      if (scrutinee.Test_Empty()) break;
      scrutinee.role = "scrutinee";
      node.Add_Child(std::move(scrutinee));
      if (!Read_TokenIf(",")) break;
    }
    Read_RequiredToken("with", "lean.parse.do-match", "expected 'with' in a do-match statement");
    AstNode arms = Read_MatchArm(Get_TokenColumn(Get_Token()), true, Stop{});
    node.Add_Child(std::move(arms));
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "for") {
    Read_Token();
    AstNode node("Lean.Do.For");
    AstNode pattern = Read_Pattern(0, Stop{0, false, {"in"}});
    if (!pattern.Test_Empty()) {
      pattern.role = "pattern";
      node.Add_Child(std::move(pattern));
    }
    Read_RequiredToken("in", "lean.parse.do-for", "expected 'in' in a for loop");
    Stop iterableStop;
    iterableStop.terminators = {"do"};
    AstNode iterable = Read_Term(0, iterableStop);
    if (!iterable.Test_Empty()) {
      iterable.role = "iterable";
      node.Add_Child(std::move(iterable));
    }
    Read_RequiredToken("do", "lean.parse.do-for", "expected 'do' in a for loop");
    AstNode body = Read_DoBlock(Get_TokenColumn(Get_Token()), {});
    body.role = "body";
    node.Add_Child(std::move(body));
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "while") {
    Read_Token();
    AstNode node("Lean.Do.While");
    Stop conditionStop;
    conditionStop.terminators = {"do"};
    AstNode condition = Read_Term(0, conditionStop);
    if (!condition.Test_Empty()) {
      condition.role = "condition";
      node.Add_Child(std::move(condition));
    }
    Read_RequiredToken("do", "lean.parse.do-while", "expected 'do' in a while loop");
    AstNode body = Read_DoBlock(Get_TokenColumn(Get_Token()), {});
    body.role = "body";
    node.Add_Child(std::move(body));
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "return") {
    Read_Token();
    AstNode node("Lean.Do.Return");
    Stop valueStop;
    valueStop.minColumn = blockColumn;
    valueStop.inclusive = true;
    valueStop.terminators = {";", "else", "catch"};
    AstNode value = Read_Term(0, valueStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "break" || token.text == "continue") {
    Read_Token();
    AstNode node("Lean.Do.Break");
    node.text = token.text;
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "try") {
    Read_Token();
    AstNode node("Lean.Do.Try");
    AstNode body = Read_DoBlock(Get_TokenColumn(Get_Token()), {"catch"});
    body.role = "body";
    node.Add_Child(std::move(body));
    if (Read_TokenIf("catch")) {
      if (Get_Token().kind == TokenKind::Identifier && Test_Token("=>", 1)) {
        node.Add_Child(Read_NameNode("error"));
        Read_Token();
      }
      if (Read_TokenIf("=>")) {
        AstNode handler = Read_DoBlock(Get_TokenColumn(Get_Token()), {});
        handler.role = "catch";
        node.Add_Child(std::move(handler));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.text == "have" || token.text == "show" || token.text == "suffices") {
    AstNode statement;
    if (token.text == "have") statement = Read_Have(Stop{}, false);
    else if (token.text == "show") statement = Read_Show(Stop{}, false);
    else statement = Read_Suffices(Stop{}, false);
    statement.role = "stmt";
    return statement;
  }

  if (token.kind == TokenKind::Identifier && (Test_Token("\xE2\x86\x90", 1) || Test_Token("<-", 1))) {
    AstNode node("Lean.Do.Bind");
    node.Add_Child(Read_NameNode("pattern"));
    Read_Token();  // arrow
    Stop valueStop;
    valueStop.minColumn = blockColumn;
    valueStop.inclusive = true;
    valueStop.terminators = {";", "else", "catch"};
    AstNode value = Read_Term(0, valueStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Complete_Node(node, start);
    return node;
  }

  if (token.kind == TokenKind::Identifier && Test_Token(":=", 1)) {
    AstNode node("Lean.Do.Assign");
    node.Add_Child(Read_NameNode("target"));
    Read_Token();  // ':='
    Stop valueStop;
    valueStop.minColumn = blockColumn;
    valueStop.inclusive = true;
    valueStop.terminators = {";", "else", "catch"};
    AstNode value = Read_Term(0, valueStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Complete_Node(node, start);
    return node;
  }

  AstNode node("Lean.Do.Expr");
  Stop expressionStop;
  expressionStop.minColumn = blockColumn;
  expressionStop.inclusive = true;
  expressionStop.terminators = {";", "else", "catch"};
  AstNode expression = Read_Term(0, expressionStop);
  if (!expression.Test_Empty()) {
    expression.role = "value";
    node.Add_Child(std::move(expression));
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_By(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // by
  AstNode node("Lean.Term.By");
  int blockColumn = Get_TokenColumn(Get_Token());
  if (!Get_Token().lineBreakBefore) {
    // Inline `by tac`: the first tactic shares the `by` line.
    if (start < tokens_.size() && tokens_[start].lineBreakBefore) {
      // `by` itself starts the line; continuation lines align with its column.
      blockColumn = static_cast<int>(tokens_[start].span.begin.column);
    } else {
      // `by` is mid-line (e.g. a `calc` step `:= by simp`); continuation lines
      // must be indented strictly deeper than this line, so a same-indent line
      // begins a new sibling (such as the next `calc` step) instead of being
      // swallowed into this block.
      std::size_t lineStart = start;
      while (lineStart > 0 && !tokens_[lineStart].lineBreakBefore) --lineStart;
      blockColumn = static_cast<int>(tokens_[lineStart].span.begin.column) + 1;
      if (blockColumn < 1) blockColumn = 1;
    }
  }
  // Inside `(by ... )` the enclosing parenthesis contributes terminators such
  // as `,` `:` `=>` for tuple/ascription detection; those must not leak into
  // the proof itself (where e.g. `obtain ⟨j, e⟩` legitimately contains commas).
  Stop blockStop = stop;
  blockStop.terminators.erase(
      std::remove_if(blockStop.terminators.begin(), blockStop.terminators.end(),
                     [](const std::string& t) {
                       return t == "," || t == ":" || t == "=>" || t == ":=" ||
                              t == ";" || t == "<;>";
                     }),
      blockStop.terminators.end());
  AstNode tactics = Read_TacticBlock(blockColumn, blockStop);
  tactics.role = "tactics";
  node.Add_Child(std::move(tactics));
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Have(const Stop& stop, bool termBody) {
  std::size_t start = position_;
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // have
  AstNode node("Lean.Term.Have");
  if (Get_Token().kind == TokenKind::Identifier || Get_Token().kind == TokenKind::Keyword) {
    const std::string& next = Get_Token(1).text;
    if (next == ":" || next == ":=" || next == "(" || next == "{" || next == "[" ||
        next == "\xE2\xA6\x83" || next == "\xE2\x9F\xA8") {
      node.Add_Child(Read_NameNode("name"));
    }
  }
  while (!Test_End()) {
    if (Test_BinderGroupStart()) {
      AstNode binder = Read_BinderGroup();
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Test_Token("\xE2\x9F\xA8")) {
      AstNode binder = Read_Pattern(0, Stop{});
      binder.role = "binder";
      node.Add_Child(std::move(binder));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier || Test_Token("_")) {
      // Do not let the binder consume the `: type` part: the have-type may
      // span several dedented lines, which must be parsed with the have's own
      // layout column.
      AstNode binder = Read_BareBinder(false);
      if (!binder.Test_Empty()) {
        binder.role = "binder";
        node.Add_Child(std::move(binder));
        continue;
      }
    }
    break;
  }
  if (Read_TokenIf(":")) {
    Stop typeStop;
    typeStop.minColumn = column;
    typeStop.inclusive = true;
    typeStop.terminators = {":=", "|"};
    AstNode type = Read_Term(0, typeStop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }
  if (Read_TokenIf(":=")) {
    Stop valueStop;
    valueStop.minColumn = column;
    valueStop.inclusive = true;
    valueStop.terminators = {";", "in"};
    AstNode value = Read_Term(0, valueStop);
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
  } else if (Test_Token("|")) {
    AstNode body = Read_EquationList(column);
    body.role = "value";
    node.Add_Child(std::move(body));
  }
  // `have h : P` without `:=` is used as a goal-producing assertion; the
  // following tactics provide the proof.  Accept it instead of failing.
  if (termBody) {
    if (Read_TokenIf(";") || Read_TokenIf("in")) {
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    } else if (!Test_TextTerminator(stop) && Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) >= column) {
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Show(const Stop& stop, bool termBody) {
  std::size_t start = position_;
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // show
  AstNode node("Lean.Term.Show");
  Stop typeStop;
  // A term-mode `show <type> from <term>` is delimited by `from`, so the type
  // may span dedented continuation lines.  Tactic-mode `show <type>` keeps the
  // layout boundary.
  typeStop.minColumn = termBody ? 0 : column;
  typeStop.inclusive = true;
  typeStop.terminators = termBody ? std::vector<std::string>{"from", "by"}
                                  : std::vector<std::string>{"from"};
  AstNode type = Read_Term(0, typeStop);
  if (!type.Test_Empty()) {
    type.role = "type";
    node.Add_Child(std::move(type));
  }
  if (Read_TokenIf("from")) {
    AstNode proof = Read_Term(0, stop);
    if (!proof.Test_Empty()) {
      proof.role = "proof";
      node.Add_Child(std::move(proof));
    }
  } else if (Test_Token("by")) {
    // `show T by tactic` is a term-mode show with a `by` proof.
    AstNode proof = Read_Term(0, stop);
    if (!proof.Test_Empty()) {
      proof.role = "proof";
      node.Add_Child(std::move(proof));
    }
  }
  Complete_Node(node, start);
  (void)termBody;
  return node;
}

AstNode Parser::Read_Suffices(const Stop& stop, bool termBody) {
  std::size_t start = position_;
  const int column = Get_TokenColumn(Get_Token());
  Read_Token();  // suffices
  AstNode node("Lean.Term.Suffices");
  if (Get_Token().kind == TokenKind::Identifier && (Test_Token(":", 1) || Test_Token(":=", 1) || Test_Token("from", 1))) {
    node.Add_Child(Read_NameNode("name"));
  }
  if (Read_TokenIf(":")) {
    Stop typeStop;
    typeStop.minColumn = column;
    typeStop.inclusive = true;
    typeStop.terminators = {"from", "by"};
    AstNode type = Read_Term(0, typeStop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  } else if (!Test_Token("from") && !Test_Token("by")) {
    // `suffices <term> by ...` without a colon; Lean accepts both forms.
    Stop typeStop;
    typeStop.minColumn = column;
    typeStop.inclusive = true;
    typeStop.terminators = {"from", "by"};
    AstNode type = Read_Term(0, typeStop);
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
  }
  if (Read_TokenIf("from")) {
    AstNode proof = Read_Term(0, stop);
    if (!proof.Test_Empty()) {
      proof.role = "proof";
      node.Add_Child(std::move(proof));
    }
  } else if (Test_Token("by")) {
    AstNode proof = Read_By(stop);
    proof.role = "proof";
    node.Add_Child(std::move(proof));
  }
  if (termBody) {
    if (Read_TokenIf(";") || Read_TokenIf("in")) {
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    } else if (!Test_TextTerminator(stop) && Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) >= column) {
      AstNode body = Read_Term(0, stop);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    }
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Calc(const Stop& stop) {
  std::size_t start = position_;
  const int calcColumn = Get_TokenColumn(Get_Token());
  Read_Token();  // calc
  AstNode node("Lean.Term.Calc");
  // Two layouts occur in practice:
  //   `:= calc` at the end of a line, steps on following lines (use step indentation);
  //   `calc step ...` with the first step inline (use the `calc` column).
  const bool inlineFirst = !Get_Token().lineBreakBefore;
  int blockColumn = -1;
  while (!Test_End() && !Test_Stop(stop)) {
    if (Test_Token("end") || Test_Token("|")) break;
    if (Get_Token().lineBreakBefore) {
      if (inlineFirst) {
        if (Get_TokenColumn(Get_Token()) <= calcColumn) break;
      } else if (blockColumn > 0 && Get_TokenColumn(Get_Token()) < blockColumn) {
        break;
      }
    }
    std::size_t stepStart = position_;
    const int stepColumn = Get_TokenColumn(Get_Token());
    if (blockColumn < 0) blockColumn = stepColumn;
    AstNode step("Lean.CalcStep");

    Stop lhsStop;
    lhsStop.minColumn = stepColumn;
    lhsStop.inclusive = true;
    lhsStop.terminators = Get_RelationTerminator();
    AstNode lhs = Read_Term(0, lhsStop);
    if (lhs.Test_Empty()) break;
    lhs.role = "lhs";
    step.Add_Child(std::move(lhs));

    if (!Test_RelationSymbol(Get_Token().text)) {
      Write_Error(Get_Token(), "lean.parse.calc", "expected a relation symbol in a calc step");
      Complete_Node(step, stepStart);
      node.Add_Child(std::move(step));
      break;
    }
    AstNode relation("Lean.CalcRelation", "relation");
    relation.text = Read_Token().text;
    step.Add_Child(std::move(relation));

    Stop rhsStop;
    rhsStop.minColumn = stepColumn;
    rhsStop.inclusive = true;
    rhsStop.terminators = {":="};
    AstNode rhs = Read_Term(0, rhsStop);
    if (!rhs.Test_Empty()) {
      rhs.role = "rhs";
      step.Add_Child(std::move(rhs));
    }
    Read_RequiredToken(":=", "lean.parse.calc", "expected ':=' in a calc step");

    Stop proofStop;
    proofStop.minColumn = stepColumn;
    proofStop.inclusive = true;
    proofStop.terminators = {"|"};
    AstNode proof = Read_Term(0, proofStop);
    if (!proof.Test_Empty()) {
      proof.role = "proof";
      step.Add_Child(std::move(proof));
    }
    Complete_Node(step, stepStart);
    node.Add_Child(std::move(step));

    if (!Get_Token().lineBreakBefore) break;
    if (Test_Stop(stop)) break;
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_Quotation(const Stop& stop) {
  std::size_t start = position_;
  Token backticks = Read_Token();
  AstNode node("Lean.Term.Quotation");
  const int count = static_cast<int>(backticks.text.size());
  node.Set_Attribute("typed", count >= 2 ? "true" : "false");
  if (Get_Token().kind == TokenKind::Identifier && !Test_Token("(")) {
    node.Set_Attribute("category", Get_Token().text);
    Read_Token();
  }
  if (!Read_TokenIf("(")) {
    Write_Error(Get_Token(), "lean.parse.quotation", "expected '(' after a quotation");
    Complete_Node(node, start);
    return node;
  }
  std::string raw;
  int depth = 1;
  while (!Test_End() && depth > 0) {
    if (Test_Token(")") && depth == 1) {
      Read_Token();
      --depth;
      break;
    }
    if (Test_Token("(")) {
      ++depth;
      raw.push_back('(');
      Read_Token();
      continue;
    }
    if (Test_Token(")")) {
      --depth;
      raw.push_back(')');
      Read_Token();
      continue;
    }
    if (Test_Token("$") && Test_Token("(", 1)) {
      Read_Token();
      AstNode antiquotation = Read_BalancedBlock("antiquotation");
      antiquotation.kind = "Lean.Term.Antiquot";
      node.Add_Child(std::move(antiquotation));
      raw.push_back('$');
      raw += antiquotation.text;
      continue;
    }
    if (Test_Token("$") && Get_Token(1).kind == TokenKind::Identifier) {
      Read_Token();
      AstNode antiquotation("Lean.Term.Antiquot", "antiquotation");
      antiquotation.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
      Read_Token();
      node.Add_Child(std::move(antiquotation));
      raw.push_back('$');
      raw += antiquotation.text;
      continue;
    }
    if (!raw.empty()) raw.push_back(' ');
    raw += Get_Token().text;
    Read_Token();
  }
  node.Set_Attribute("raw", raw);
  Complete_Node(node, start);
  (void)stop;
  return node;
}

AstNode Parser::Read_Hole() {
  std::size_t start = position_;
  Read_Token();  // '?'
  AstNode node("Lean.Term.Hole");
  node.text = "?";
  if (Get_Token().kind == TokenKind::Identifier) {
    node.text += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
    Read_Token();
  }
  Complete_Node(node, start);
  return node;
}

AstNode Parser::New_Application(AstNode function, AstNode argument) {
  AstNode node("Lean.Term.App");
  node.span.begin = function.span.begin;
  node.span.end = argument.span.end;
  function.role = "fn";
  node.Add_Child(std::move(function));
  argument.role = "arg";
  node.Add_Child(std::move(argument));
  return node;
}

bool Parser::Test_ArgumentStart(const Token& token) const {
  if (token.kind == TokenKind::EndOfFile) return false;
  if (token.kind == TokenKind::Identifier || token.kind == TokenKind::Number ||
      token.kind == TokenKind::String || token.kind == TokenKind::Character) {
    return true;
  }
  if (token.kind == TokenKind::Keyword) {
    static const std::set<std::string> keywords = {
        "fun", "let", "if", "match", "do", "by", "have", "show", "suffices", "calc",
        "forall", "exists", "\xCE\xBB", "\xCE\xA0",
    };
    return keywords.find(token.text) != keywords.end();
  }
  if (token.kind == TokenKind::Symbol) {
    static const std::set<std::string> symbols = {
        "(", "{", "[", "\xE2\x9F\xA8", "\xE2\x9F\xAA", "\xE2\x80\xB9", "@", "#", "?", "`", "``",
        "\xC2\xB7",
        "\xE2\x88\x80", "\xE2\x88\x83", "\xE2\xA6\x83", "\xE2\x81\x85", "|", "\xE2\x80\x96", "'", "..",
        // Coercion arrows may start a tactic argument, e.g. `by_cases ↑w ∈ D`.
        "\xE2\x86\x91", "\xE2\x86\x93",
        // Term atoms that may start an argument: ∅ (empty set), ⊤ (true), ⊥ (false).
        "\xE2\x88\x85", "\xE2\x8A\xA4", "\xE2\x8A\xA5",
    };
    return symbols.find(token.text) != symbols.end() || Test_BigOperatorSymbol(token.text);
  }
  return false;
}

// ---------------------------------------------------------------------------
// Patterns
// ---------------------------------------------------------------------------

AstNode Parser::Read_Pattern(int minimumPrecedence, const Stop& stop) {
  AstNode lhs = Read_PatternAtom(stop);
  if (lhs.Test_Empty()) return lhs;
  while (!Test_End() && !Test_Stop(stop)) {
    std::size_t before = position_;
    const Token token = Get_Token();
    OperatorInfo info;
    // `|` separates rcases alternatives at the top level (it is a stop
    // terminator there), but inside parentheses it is an or-pattern, e.g.
    // `rcases i with (i | i) | (i | i)`.
    if (token.text == "|") {
      Read_Token();
      AstNode rhs = Read_Pattern(0, stop);
      AstNode node("Lean.Pattern.Op");
      node.text = "|";
      lhs.role = "lhs";
      node.Add_Child(std::move(lhs));
      if (!rhs.Test_Empty()) {
        rhs.role = "rhs";
        node.Add_Child(std::move(rhs));
      }
      Complete_Node(node, before);
      lhs = std::move(node);
      continue;
    }
    if (Find_Operator(token.text, info) && info.arity == 2) {
      if (info.precedence < minimumPrecedence) break;
      Read_Token();
      int rhsMinimum = info.precedence + 1;
      if (info.associativity == Associativity::Right) rhsMinimum = info.precedence;
      AstNode rhs = Read_Pattern(rhsMinimum, stop);
      AstNode node("Lean.Pattern.Op");
      node.text = token.text;
      lhs.role = "lhs";
      node.Add_Child(std::move(lhs));
      if (!rhs.Test_Empty()) {
        rhs.role = "rhs";
        node.Add_Child(std::move(rhs));
      }
      Complete_Node(node, before);
      lhs = std::move(node);
      continue;
    }
    if (Test_ArgumentStart(token)) {
      AstNode argument = Read_PatternArgument(stop);
      if (argument.Test_Empty()) break;
      AstNode node("Lean.Pattern.App");
      lhs.role = "fn";
      node.Add_Child(std::move(lhs));
      argument.role = "arg";
      node.Add_Child(std::move(argument));
      Complete_Node(node, before);
      lhs = std::move(node);
      continue;
    }
    break;
  }
  return lhs;
}

AstNode Parser::Read_PatternAtom(const Stop& stop) {
  const Token token = Get_Token();
  std::size_t start = position_;

  if (token.kind == TokenKind::Identifier) {
    if (token.text == "_") {
      Read_Token();
      AstNode node("Lean.Pattern.Wildcard");
      node.text = "_";
      Complete_Node(node, start);
      return node;
    }
    AstNode node("Lean.Pattern.Name");
    node.text = token.value.empty() ? token.text : token.value;
    Read_Token();
    while (Test_Token(".") && (Get_Token(1).kind == TokenKind::Identifier ||
                               Get_Token(1).kind == TokenKind::Keyword ||
                               Get_Token(1).kind == TokenKind::Number)) {
      Read_Token();
      Token part = Read_Token();
      node.text.push_back('.');
      node.text += part.value.empty() ? part.text : part.value;
    }
    Complete_Node(node, start);
    if (Test_Token("@") && !Test_Token("=>", 1)) {
      Read_Token();
      AstNode bind("Lean.Pattern.Bind");
      node.role = "name";
      bind.Add_Child(std::move(node));
      AstNode child = Read_PatternAtom(stop);
      if (!child.Test_Empty()) {
        child.role = "pattern";
        bind.Add_Child(std::move(child));
      }
      Complete_Node(bind, start);
      return bind;
    }
    return node;
  }

  if (token.kind == TokenKind::Number || token.kind == TokenKind::String ||
      token.kind == TokenKind::Character) {
    Read_Token();
    AstNode node("Lean.Pattern.Literal");
    node.text = token.text;
    node.Set_Attribute("literalKind", Get_LiteralKind(token));
    node.Set_Attribute("value", token.value);
    Complete_Node(node, start);
    return node;
  }

  if (token.kind != TokenKind::Symbol) return {};

  if (token.text == "." && Test_Token("(", 1)) {
    // Inaccessible/dot pattern `.(expr)`.
    Read_Token();  // '.'
    AstNode inner = Read_PatternParenthesized(stop);
    if (start < tokens_.size()) inner.span.begin = tokens_[start].span.begin;
    return inner;
  }
  if (token.text == "." && (Get_Token(1).kind == TokenKind::Identifier || Get_Token(1).kind == TokenKind::Number)) {
    return Read_DotName("Lean.Pattern.Name", "name");
  }
  if (token.text == "(") return Read_PatternParenthesized(stop);
  if (token.text == "@") {
    Read_Token();
    AstNode node("Lean.Pattern.Explicit");
    AstNode inner = Read_Pattern(90, stop);
    if (!inner.Test_Empty()) {
      inner.role = "inner";
      node.Add_Child(std::move(inner));
    }
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "\xE2\x9F\xA8") {
    Read_Token();
    AstNode node("Lean.Pattern.Anonymous");
    while (!Test_End() && !Test_Token("\xE2\x9F\xA9")) {
      if (Read_TokenIf(",")) continue;
      Stop inner;
      inner.terminators = {",", "\xE2\x9F\xA9"};
      AstNode item = Read_Pattern(0, inner);
      if (!item.Test_Empty()) {
        item.role = "item";
        node.Add_Child(std::move(item));
      } else {
        break;
      }
    }
    Read_RequiredToken("\xE2\x9F\xA9", "lean.parse.pattern", "expected '⟩' in a constructor pattern");
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "{") {
    Read_Token();
    AstNode node("Lean.Pattern.Struct");
    while (!Test_End() && !Test_Token("}")) Read_Token();
    Read_TokenIf("}");
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "[") {
    Read_Token();
    AstNode node("Lean.Pattern.List");
    while (!Test_End() && !Test_Token("]")) {
      if (Read_TokenIf(",")) continue;
      Stop inner;
      inner.terminators = {",", "]"};
      AstNode item = Read_Pattern(0, inner);
      if (!item.Test_Empty()) {
        item.role = "item";
        node.Add_Child(std::move(item));
      } else {
        break;
      }
    }
    Read_RequiredToken("]", "lean.parse.pattern", "expected ']' in a list pattern");
    Complete_Node(node, start);
    return node;
  }
  // Coercion prefixes in patterns / simp lists, e.g. `↓h`.
  if ((token.text == "\xE2\x86\x93" || token.text == "\xE2\x86\x91") &&
      Get_Token(1).kind == TokenKind::Identifier) {
    Read_Token();
    AstNode inner = Read_PatternAtom(stop);
    AstNode node("Lean.Pattern.Op");
    node.text = token.text;
    node.Set_Attribute("fixity", "prefix");
    if (!inner.Test_Empty()) {
      inner.role = "operand";
      node.Add_Child(std::move(inner));
    }
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "-" && Get_Token(1).kind != TokenKind::Number) {
    Read_Token();
    AstNode node("Lean.Pattern.Wildcard");
    node.text = "-";
    Complete_Node(node, start);
    return node;
  }
  if (token.text == "-" && Get_Token(1).kind == TokenKind::Number) {
    Read_Token();
    Token number = Read_Token();
    AstNode node("Lean.Pattern.Literal");
    node.text = "-" + number.text;
    node.Set_Attribute("literalKind", "number");
    Complete_Node(node, start);
    return node;
  }
  return {};
}

AstNode Parser::Read_PatternArgument(const Stop& stop) {
  if (Test_Token("(")) return Read_PatternParenthesized(stop);
  if (Test_Token("[")) {
    std::size_t start = position_;
    Read_Token();
    AstNode node("Lean.Pattern.List");
    while (!Test_End() && !Test_Token("]")) {
      if (Read_TokenIf(",")) continue;
      Stop inner;
      inner.terminators = {",", "]"};
      AstNode item = Read_Pattern(0, inner);
      if (!item.Test_Empty()) {
        item.role = "item";
        node.Add_Child(std::move(item));
      } else {
        break;
      }
    }
    Read_RequiredToken("]", "lean.parse.pattern", "expected ']' in a list pattern");
    Complete_Node(node, start);
    return node;
  }
  if (Test_Token("\xE2\x9F\xA8")) {
    std::size_t start = position_;
    Read_Token();
    AstNode node("Lean.Pattern.Anonymous");
    while (!Test_End() && !Test_Token("\xE2\x9F\xA9")) {
      if (Read_TokenIf(",")) continue;
      Stop inner;
      inner.terminators = {",", "\xE2\x9F\xA9"};
      AstNode item = Read_Pattern(0, inner);
      if (!item.Test_Empty()) {
        item.role = "item";
        node.Add_Child(std::move(item));
      } else {
        break;
      }
    }
    Read_RequiredToken("\xE2\x9F\xA9", "lean.parse.pattern", "expected '⟩' in a constructor pattern");
    Complete_Node(node, start);
    return node;
  }
  if (Test_Token("@")) {
    std::size_t start = position_;
    Read_Token();
    AstNode node("Lean.Pattern.Explicit");
    AstNode inner = Read_PatternAtom(stop);
    if (!inner.Test_Empty()) {
      inner.role = "inner";
      node.Add_Child(std::move(inner));
    }
    Complete_Node(node, start);
    return node;
  }
  return Read_PatternAtom(stop);
}

AstNode Parser::Read_PatternParenthesized(const Stop& stop) {
  std::size_t start = position_;
  Read_Token();  // '('
  if (Read_TokenIf(")")) {
    AstNode node("Lean.Pattern.Unit");
    Complete_Node(node, start);
    return node;
  }
  if (Get_Token().kind == TokenKind::Identifier && Test_Token(":=", 1)) {
    AstNode node("Lean.Pattern.Named", "named");
    node.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
    Read_Token();
    Read_Token();
    AstNode value = Read_Pattern(0, Stop{0, false, {")"}});
    if (!value.Test_Empty()) {
      value.role = "value";
      node.Add_Child(std::move(value));
    }
    Read_RequiredToken(")", "lean.parse.pattern", "expected ')' after a named pattern");
    Complete_Node(node, start);
    return node;
  }
  Stop inner;
  inner.terminators = {",", ")", ":"};
  AstNode first = Read_Pattern(0, inner);
  if (Read_TokenIf(":")) {
    Stop typeStop;
    typeStop.terminators = {")"};
    AstNode type = Read_Term(0, typeStop);
    AstNode node("Lean.Pattern.Ascribe");
    if (!first.Test_Empty()) {
      first.role = "pattern";
      node.Add_Child(std::move(first));
    }
    if (!type.Test_Empty()) {
      type.role = "type";
      node.Add_Child(std::move(type));
    }
    Read_RequiredToken(")", "lean.parse.pattern", "expected ')' after a pattern ascription");
    Complete_Node(node, start);
    return node;
  }
  if (Read_TokenIf(",")) {
    AstNode node("Lean.Pattern.Tuple");
    if (!first.Test_Empty()) {
      first.role = "item";
      node.Add_Child(std::move(first));
    }
    while (!Test_End() && !Test_Token(")")) {
      Stop itemStop;
      itemStop.terminators = {",", ")"};
      AstNode item = Read_Pattern(0, itemStop);
      if (!item.Test_Empty()) {
        item.role = "item";
        node.Add_Child(std::move(item));
      }
      if (!Read_TokenIf(",")) break;
    }
    Read_RequiredToken(")", "lean.parse.pattern", "expected ')' at the end of a tuple pattern");
    Complete_Node(node, start);
    return node;
  }
  Read_RequiredToken(")", "lean.parse.pattern", "expected ')'");
  if (first.Test_Empty()) {
    AstNode node("Lean.Pattern.Unit");
    Complete_Node(node, start);
    return node;
  }
  if (start < tokens_.size()) first.span.begin = tokens_[start].span.begin;
  if (position_ > start) first.span.end = tokens_[position_ - 1].span.end;
  (void)stop;
  return first;
}

// ---------------------------------------------------------------------------
// Tactics
// ---------------------------------------------------------------------------

AstNode Parser::Read_TacticBlock(int blockColumn, const Stop& outer) {
  AstNode node("Lean.Tactic.Seq");
  bool afterSeparator = false;
  while (!Test_End()) {
    if (blockColumn <= 0) break;
    // A `;`/`<;>` at the end of a line explicitly continues the sequence, so
    // the following tactic may start at any indentation.
    if (!afterSeparator && Get_Token().lineBreakBefore &&
        Get_TokenColumn(Get_Token()) < blockColumn) {
      break;
    }
    if (Test_Token("end") && static_cast<int>(Get_Token().span.begin.column) <= blockColumn) break;
    bool stop = false;
    for (const auto& terminator : outer.terminators) {
      if (Test_Token(terminator)) {
        stop = true;
        break;
      }
    }
    if (stop) break;
    afterSeparator = false;

    if (Test_Token("\xC2\xB7")) {  // ·
      std::size_t focusStart = position_;
      Read_Token();
      AstNode focus("Lean.Tactic.Focus");
      const int childColumn = Get_TokenColumn(Get_Token());
      AstNode body = Read_TacticBlock(childColumn, outer);
      body.role = "body";
      focus.Add_Child(std::move(body));
      Complete_Node(focus, focusStart);
      node.Add_Child(std::move(focus));
      continue;
    }

    std::size_t before = position_;
    // Tactic arguments must stop at the block's layout boundary, otherwise a
    // term argument swallows the following tactic (e.g. `obtain`, `simp`) as
    // an application argument.  The enclosing command's layout column is too
    // shallow for this, so pin the stop to the tactic block column.
    Stop tacticStop = outer;
    tacticStop.minColumn = blockColumn;
    tacticStop.inclusive = true;
    AstNode tactic = Read_Tactic(tacticStop);
    if (!tactic.Test_Empty()) node.Add_Child(std::move(tactic));
    if (position_ == before) break;

    if (Read_TokenIf(";") || Read_TokenIf("<;>")) {
      afterSeparator = true;
      continue;
    }
    if (Test_End()) break;
    if (Get_Token().lineBreakBefore) {
      if (Get_TokenColumn(Get_Token()) < blockColumn) break;
      continue;
    }
    break;
  }
  return node;
}

AstNode Parser::Read_Tactic(const Stop& outer) {
  std::size_t start = position_;
  if (Test_Token("(")) {
    Read_Token();
    AstNode node("Lean.Tactic.Group");
    AstNode body = Read_TacticBlock(Get_TokenColumn(Get_Token()), Stop{0, false, {")"}});
    body.role = "body";
    node.Add_Child(std::move(body));
    Read_TokenIf(")");
    Complete_Node(node, start);
    return node;
  }
  if (Test_Token("[")) {
    // Tactic list applied goal-by-goal: `[tac₁; tac₂]`.
    Read_Token();
    AstNode node("Lean.Tactic.List");
    Stop entryStop{0, false, {";", ",", "]"}};
    while (!Test_End() && !Test_Token("]")) {
      if (Read_TokenIf(";") || Read_TokenIf(",")) continue;
      std::size_t before = position_;
      AstNode tactic = Read_Tactic(entryStop);
      if (!tactic.Test_Empty()) {
        tactic.role = "tactic";
        node.Add_Child(std::move(tactic));
      }
      if (position_ == before) Read_Token();
    }
    Read_TokenIf("]");
    Complete_Node(node, start);
    return node;
  }
  const Token token = Get_Token();
  if (token.kind != TokenKind::Identifier && token.kind != TokenKind::Keyword) return {};
  // An inline tactic (`... := by tac`, `foo <;> tac`) may have arguments that
  // continue on dedented lines belonging to the block.  Anchor the argument
  // stop to the enclosing block column instead of the tactic's own column.
  const int column = (!token.lineBreakBefore && outer.minColumn > 0)
                         ? outer.minColumn
                         : Get_TokenColumn(token);
  std::string name = token.value.empty() ? token.text : token.value;
  Read_Token();
  while (Test_Token(".") && (Get_Token(1).kind == TokenKind::Identifier ||
                             Get_Token(1).kind == TokenKind::Keyword)) {
    Read_Token();
    name.push_back('.');
    name += Get_Token(1).value.empty() ? Get_Token(1).text : Get_Token(1).value;
    Read_Token();
  }
  if (!Get_Token().lineBreakBefore && (Test_Token("?") || Test_Token("!"))) {
    name += Read_Token().text;
  }

  // `open X in <tactic>` / `set_option X in <tactic>` wrap a tactic body.
  if (name == "open" || name == "set_option") {
    AstNode node("Lean.Tactic");
    node.text = name;
    while (!Test_End() && !Test_Token("in") && !Get_Token().lineBreakBefore) Read_Token();
    if (Read_TokenIf("in")) {
      AstNode body;
      if (Get_Token().lineBreakBefore) {
        body = Read_TacticBlock(Get_TokenColumn(Get_Token()), outer);
      } else {
        body = Read_Tactic(outer);
      }
      body.role = "body";
      node.Add_Child(std::move(body));
    }
    Complete_Node(node, start);
    return node;
  }

  // `map_tacs [tac₁ ; tac₂]` takes a list of tactics separated by `;`/`,`.
  if (name == "map_tacs" && Test_Token("[")) {
    AstNode node("Lean.Tactic");
    node.text = name;
    Read_Token();  // '['
    Stop entryStop{0, false, {";", ",", "]"}};
    while (!Test_End() && !Test_Token("]")) {
      if (Read_TokenIf(";") || Read_TokenIf(",")) continue;
      std::size_t before = position_;
      AstNode tactic = Read_Tactic(entryStop);
      if (!tactic.Test_Empty()) {
        tactic.role = "tactic";
        node.Add_Child(std::move(tactic));
      }
      if (position_ == before) Read_Token();
    }
    Read_TokenIf("]");
    Complete_Node(node, start);
    return node;
  }

  if (name == "case" || name == "next") {
    AstNode node("Lean.Tactic");
    node.text = name;
    std::string tag;
    while (!Test_End() && !Test_Token("=>")) {
      if (!tag.empty()) tag.push_back(' ');
      tag += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
      Read_Token();
    }
    if (!tag.empty()) node.Set_Attribute("tag", tag);
    Read_RequiredToken("=>", "lean.parse.tactic", "expected '=>' after a case tag");
    AstNode body = Read_TacticArm("body");
    node.Add_Child(std::move(body));
    Complete_Node(node, start);
    return node;
  }

  if (name == "first") {
    AstNode node("Lean.Tactic");
    node.text = name;
    // Each `|` here separates alternatives, so it must never be read as an
    // absolute-value delimiter inside an alternative.
    const bool previousAbsoluteBar = absoluteBarDisabled_;
    absoluteBarDisabled_ = true;
    while (Read_TokenIf("|")) {
      AstNode alternative = Read_Tactic(outer);
      if (!alternative.Test_Empty()) {
        alternative.role = "alternative";
        node.Add_Child(std::move(alternative));
      } else {
        break;
      }
    }
    absoluteBarDisabled_ = previousAbsoluteBar;
    if (node.children.empty()) {
      AstNode body = Read_TacticArm("body");
      node.Add_Child(std::move(body));
    }
    Complete_Node(node, start);
    return node;
  }

  if (name == "all_goals" || name == "any_goals" || name == "try" || name == "repeat" ||
      name == "focus" || name == "iterate") {
    AstNode node("Lean.Tactic");
    node.text = name;
    // `iterate N tac` takes a numeric count before the tactic.
    if (name == "iterate" && Get_Token().kind == TokenKind::Number) Read_Token();
    if (Test_Token("\xC2\xB7")) {
      std::size_t focusStart = position_;
      Read_Token();
      AstNode focus("Lean.Tactic.Focus");
      AstNode body = Read_TacticBlock(Get_TokenColumn(Get_Token()), outer);
      body.role = "body";
      focus.Add_Child(std::move(body));
      Complete_Node(focus, focusStart);
      node.Add_Child(std::move(focus));
    } else if (Get_Token().lineBreakBefore) {
      AstNode body = Read_TacticBlock(Get_TokenColumn(Get_Token()), outer);
      body.role = "body";
      node.Add_Child(std::move(body));
    } else {
      AstNode body = Read_Tactic(outer);
      if (!body.Test_Empty()) {
        body.role = "body";
        node.Add_Child(std::move(body));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (name == "calc") {
    AstNode node("Lean.Tactic");
    node.text = name;
    position_ = start;  // Read_Calc consumes the 'calc' keyword itself.
    Stop calcStop;
    calcStop.terminators = {"end"};
    AstNode calculation = Read_Calc(calcStop);
    calculation.role = "statement";
    node.Add_Child(std::move(calculation));
    Complete_Node(node, start);
    return node;
  }

  if (name == "have") {
    AstNode node("Lean.Tactic");
    node.text = name;
    position_ = start;  // Read_Have consumes the 'have' keyword itself.
    node.Add_Child(Read_Have(outer, false));
    Complete_Node(node, start);
    return node;
  }
  if (name == "show") {
    AstNode node("Lean.Tactic");
    node.text = name;
    position_ = start;
    node.Add_Child(Read_Show(outer, false));
    Complete_Node(node, start);
    return node;
  }
  if (name == "suffices") {
    AstNode node("Lean.Tactic");
    node.text = name;
    position_ = start;
    node.Add_Child(Read_Suffices(outer, false));
    Complete_Node(node, start);
    return node;
  }
  if (name == "conv" || name == "conv_lhs" || name == "conv_rhs" ||
      name == "conv_entire_goal" || name == "as_aux_lemma") {
    AstNode node("Lean.Tactic");
    node.text = name;
    // Optional `at <location>`, e.g. `conv at N in ...` or `conv_lhs at j => ...`.
    if (name != "as_aux_lemma" && Read_TokenIf("at")) {
      while (!Test_End() && !Get_Token().lineBreakBefore) {
        if (Test_Token("*") || Test_Token("\xE2\x8A\xA2") ||
            Get_Token().kind == TokenKind::Identifier) {
          AstNode location("Lean.Tactic.Location", "location");
          location.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
          Read_Token();
          node.Add_Child(std::move(location));
          continue;
        }
        break;
      }
    }
    if (name != "as_aux_lemma" && Read_TokenIf("in")) {
      Stop targetStop;
      targetStop.terminators = {"=>"};
      AstNode target = Read_Term(0, targetStop);
      if (!target.Test_Empty()) {
        target.role = "target";
        node.Add_Child(std::move(target));
      }
    }
    Read_RequiredToken("=>", "lean.parse.tactic", "expected '=>' after 'conv'");
    AstNode body;
    if (Get_Token().lineBreakBefore) body = Read_TacticBlock(Get_TokenColumn(Get_Token()), Stop{});
    else body = Read_Tactic(Stop{});
    body.role = "body";
    node.Add_Child(std::move(body));
    Complete_Node(node, start);
    return node;
  }

  if (name == "haveI" || name == "letI") {
    AstNode node("Lean.Tactic");
    node.text = name;
    Stop localStop = outer;
    // Anchor the local definition's value to the tactic's own indentation so a
    // following tactic on the next line is not swallowed as an argument.
    localStop.minColumn = std::max(localStop.minColumn, column);
    localStop.inclusive = true;
    if (Read_TokenIf(":")) {
      Stop typeStop = localStop;
      typeStop.terminators.push_back(":=");
      AstNode type = Read_Term(0, typeStop);
      if (!type.Test_Empty()) {
        type.role = "type";
        node.Add_Child(std::move(type));
      }
    }
    if (Read_TokenIf(":=")) {
      AstNode value = Read_Term(0, localStop);
      if (!value.Test_Empty()) {
        value.role = "value";
        node.Add_Child(std::move(value));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  if (name == "let") {
    AstNode node("Lean.Tactic");
    node.text = name;
    if (Read_TokenIf("mut")) node.Set_Attribute("mutable", "true");
    if (Test_Token("(") || Test_Token("\xE2\x9F\xA8") || Test_Token("[")) {
      // Tactic `let` also binds destructuring patterns, e.g.
      // `let ⟨I, m, j, l⟩ := ...` or `let (a, b) := ...`.
      AstNode pattern = Read_Pattern(0, Stop{0, false, {":=", ":"}});
      if (!pattern.Test_Empty()) {
        pattern.role = "pattern";
        node.Add_Child(std::move(pattern));
      }
    } else if (Get_Token().kind == TokenKind::Identifier) {
      node.Add_Child(Read_NameNode("name"));
    }
    // Binder parameters of the local definition, e.g. `let f x y := ...`.
    while (!Test_End()) {
      if (Test_Token(":") || Test_Token(":=") || Test_Token("end")) break;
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
    Stop localStop = outer;
    // Anchor the local definition's value to the tactic's own indentation so a
    // following tactic on the next line is not swallowed as an argument.
    localStop.minColumn = std::max(localStop.minColumn, column);
    localStop.inclusive = true;
    if (Read_TokenIf(":")) {
      Stop typeStop = localStop;
      typeStop.terminators.push_back(":=");
      AstNode type = Read_Term(0, typeStop);
      if (!type.Test_Empty()) {
        type.role = "type";
        node.Add_Child(std::move(type));
      }
    }
    if (Read_TokenIf(":=")) {
      AstNode value = Read_Term(0, localStop);
      if (!value.Test_Empty()) {
        value.role = "value";
        node.Add_Child(std::move(value));
      }
    }
    Complete_Node(node, start);
    return node;
  }

  AstNode tail = Read_TacticTail(name, column);
  if (!tail.Test_Empty() && start < tokens_.size()) tail.span.begin = tokens_[start].span.begin;
  return tail;
}

// Tactic configuration blocks look like `(config := ...)`, `(discharger := ...)`
// or `(maxSteps := 100)`.  A parenthesized *term* such as `(f a)` must not be
// swallowed as configuration, so require the `name :=` shape.
bool Parser::Test_TacticConfig() const {
  if (!Test_Token("(")) return false;
  const Token& name = Get_Token(1);
  if (name.kind != TokenKind::Identifier && name.kind != TokenKind::Keyword) return false;
  return Test_Token(":=", 2);
}

AstNode Parser::Read_TacticTail(const std::string& name, int tacticColumn) {
  std::size_t start = position_;
  AstNode node("Lean.Tactic");
  node.text = name;

  if (Test_TacticConfig()) node.Add_Child(Read_BalancedBlock("config"));

  Stop stop;
  stop.minColumn = tacticColumn;
  stop.inclusive = true;
  stop.terminators = {"at", "with", "using", "using!", "generalizing", "only", ";", "<;>", "|", "end"};

  while (!Test_End()) {
    if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= tacticColumn) {
      // Continuation keywords may be less indented than the tactic itself
      // (e.g. `simpa [...]` followed by a dedented `using ...` line).
      const std::string& next = Get_Token().text;
      const bool continuation =
          next == "using" || next == "using!" || next == "with" || next == "at" ||
          next == "generalizing" || next == "only" || next == ";" || next == "<;>" ||
          next == "[" || next == "(" || next == "{" || next == "\xE2\x9F\xA8" ||
          next == "\xE2\xA6\x83";
      if (!continuation) break;
    }
    if (Test_Token("end")) break;
    // A focus bullet starts a new tactic even when it is indented deeper than
    // the current one (e.g. `refine ⟨..., ?_⟩` followed by `· obtain ...`).
    // A `·` on the same line is a term placeholder argument (`by_cases · ∈ K`).
    if (Test_Token("\xC2\xB7") && Get_Token().lineBreakBefore) break;
    if (Get_Token().lineBreakBefore && (Test_Token("case") || Test_Token("next"))) break;
    if (Test_Token("|") && Test_AbsoluteBarStart()) {
      AstNode argument = Read_Term(0, stop);
      if (!argument.Test_Empty()) {
        argument.role = "argument";
        node.Add_Child(std::move(argument));
        continue;
      }
    }
    // Destructuring tactics accept alternative patterns, e.g.
    // `obtain p₁ | p₂ := e`.
    if (Test_Token("|") && (name == "obtain" || name == "rcases" || name == "rintro")) {
      Read_Token();
      AstNode pattern = Read_Term(0, stop);
      if (!pattern.Test_Empty()) {
        pattern.role = "argument";
        node.Add_Child(std::move(pattern));
      }
      continue;
    }
    // Trailing configuration blocks such as `simp only [...] (disch := ...)`.
    if (Test_TacticConfig()) {
      node.Add_Child(Read_BalancedBlock("config"));
      continue;
    }
    // Tactics accept comma-separated arguments, e.g. `induction a, b using ...`.
    if (Test_Token(",")) {
      Read_Token();
      continue;
    }
    // Some tactics take a colon argument, e.g. `ext : 2`.
    if (Test_Token(":")) {
      Read_Token();
      AstNode argument = Read_Term(0, stop);
      if (!argument.Test_Empty()) {
        argument.role = "argument";
        node.Add_Child(std::move(argument));
      }
      continue;
    }
    // Simp-like configuration flags such as `-dsimp`, `+contextual`, `+arith`.
    static const std::set<std::string> flagTactics = {
        "simp", "simpa", "simp_all", "simp_intro", "norm_num", "bound", "positivity",
        "grind", "aesop", "fun_prop", "gcongr", "measurability", "ring", "linarith",
        "nlinarith", "omega", "field_simp", "conv", "simp_rw", "clear",
    };
    const bool minusFlag = Test_Token("-") && flagTactics.count(name) > 0;
    if ((Test_Token("+") || minusFlag) && Get_Token(1).kind == TokenKind::Identifier) {
      AstNode flag("Lean.Tactic.Flag", "flag");
      flag.text = Read_Token().text;
      flag.text += Read_Token().text;
      node.Add_Child(std::move(flag));
      continue;
    }
    // Bare `-`/`+` flags such as `clear * -` or `simp +` that are not followed
    // by a named configuration option.
    if ((Test_Token("+") || Test_Token("-")) && flagTactics.count(name) > 0) {
      AstNode keyword("Lean.Tactic.Keyword", "keyword");
      keyword.text = Read_Token().text;
      node.Add_Child(std::move(keyword));
      continue;
    }
    bool stopNow = false;
    for (const auto& terminator : stop.terminators) {
      if (Test_Token(terminator)) {
        stopNow = true;
        break;
      }
    }
    if (stopNow) {
      if (Test_Token("at")) {
        Read_Token();
        while (!Test_End()) {
          if (Get_Token().lineBreakBefore) break;
          if (Test_Token("*") || Test_Token("\xE2\x8A\xA2")) {
            AstNode location("Lean.Tactic.Location", "location");
            location.text = Read_Token().text;
            node.Add_Child(std::move(location));
            continue;
          }
          if (Get_Token().kind == TokenKind::Identifier) {
            AstNode location("Lean.Tactic.Location", "location");
            location.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
            Read_Token();
            node.Add_Child(std::move(location));
            continue;
          }
          break;
        }
        // After an `at <location>` clause the tactic is complete; a following
        // line begins a new tactic rather than another argument.
        if (Get_Token().lineBreakBefore) break;
        continue;
      }
      if (Test_Token("with")) {
        Read_Token();
        if (Test_Token("|")) {
          while (Test_Token("|")) {
            std::size_t armStart = position_;
            Read_Token();
            AstNode arm("Lean.Tactic.Arm");
            std::string tag;
            while (!Test_End() && !Test_Token("=>")) {
              if (!tag.empty()) tag.push_back(' ');
              if (Get_Token().kind == TokenKind::Identifier) {
                // Keep pattern variables (`iha`, `ihb`, ...) as nodes so the
                // evaluator can recognise them as locally bound names.
                AstNode patternName("Lean.Pattern.Name", "tag");
                patternName.text =
                    Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
                arm.Add_Child(std::move(patternName));
              }
              tag += Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
              Read_Token();
            }
            arm.Set_Attribute("tag", tag);
            Read_RequiredToken("=>", "lean.parse.tactic", "expected '=>' in a 'with' arm");
            AstNode body = Read_TacticArm("body");
            arm.Add_Child(std::move(body));
            Complete_Node(arm, armStart);
            node.Add_Child(std::move(arm));
          }
        } else if (name == "induction" || name == "cases") {
          // `induction x with <tactic>` applies a tactic to every generated
          // goal, e.g. `induction q using recOnHorner with simp_all [...]`.
          AstNode body = Read_TacticArm("body");
          node.Add_Child(std::move(body));
        } else if (name == "rcases" || name == "obtain" || name == "rintro" ||
                   name == "injection") {
          // rcases / injection style patterns separated by '|'.
          while (!Test_End()) {
            if (Get_Token().lineBreakBefore && Get_TokenColumn(Get_Token()) <= tacticColumn) break;
            std::size_t armStart = position_;
            Stop patternStop;
            patternStop.minColumn = tacticColumn;
            patternStop.inclusive = true;
            patternStop.terminators = {"=>", "|", "<;>", ";", "generalizing", "using"};
            // Patterns are never absolute values; `|` separates alternatives.
            const bool previousAbsoluteBar = absoluteBarDisabled_;
            absoluteBarDisabled_ = true;
            // `rcases` / `obtain ... with` arms are patterns (they support
            // nested alternatives such as `((_ | _) | z)`), not terms.
            AstNode pattern = Read_Pattern(0, patternStop);
            absoluteBarDisabled_ = previousAbsoluteBar;
            if (pattern.Test_Empty()) break;
            AstNode arm("Lean.Tactic.PatternArm", "arm");
            pattern.role = "pattern";
            arm.Add_Child(std::move(pattern));
            if (Read_TokenIf("=>")) {
              AstNode body = Read_TacticArm("body");
              arm.Add_Child(std::move(body));
            }
            Complete_Node(arm, armStart);
            node.Add_Child(std::move(arm));
            if (!Read_TokenIf("|")) break;
          }
        } else {
          // `with` naming clause for other tactics (e.g. `congr! 4 with y - z -`):
          // consume the names/placeholders on the same line.
          while (!Test_End() && !Get_Token().lineBreakBefore) {
            if (Get_Token().kind == TokenKind::Identifier || Test_Token("-")) {
              Read_Token();
              continue;
            }
            break;
          }
        }
        continue;
      }
      if (Test_Token("using") || Test_Token("using!")) {
        Read_Token();
        AstNode argument = Read_Term(0, stop);
        if (!argument.Test_Empty()) {
          argument.role = "using";
          node.Add_Child(std::move(argument));
        }
        continue;
      }
      if (Test_Token("generalizing")) {
        Read_Token();
        while (Get_Token().kind == TokenKind::Identifier) {
          if (Get_Token().lineBreakBefore) break;
          AstNode nameNode("Lean.Name", "generalizing");
          nameNode.text = Get_Token().value.empty() ? Get_Token().text : Get_Token().value;
          Read_Token();
          node.Add_Child(std::move(nameNode));
        }
        continue;
      }
      if (Test_Token("only")) {
        Read_Token();
        node.Set_Attribute("only", "true");
        continue;
      }
      break;
    }

    if (Test_Token("[")) {
      AstNode lemmas = Read_ListLiteral(Stop{}, false);
      lemmas.role = "lemmas";
      node.Add_Child(std::move(lemmas));
      continue;
    }
    if (Test_Token("\xE2\x86\x90") || Test_Token("<-")) {
      Read_Token();
      node.Set_Attribute("backward", "true");
      continue;
    }
    if (Test_Token("*") || Test_Token("\xE2\x8A\xA2")) {
      AstNode location("Lean.Tactic.Location", "location");
      location.text = Read_Token().text;
      node.Add_Child(std::move(location));
      continue;
    }
    if (Get_Token().kind == TokenKind::Identifier && (Test_Token("only", 0) || Test_Token("generalizing", 0) ||
                                                Test_Token("hiding", 0) || Test_Token("replacing", 0))) {
      // Already handled above for the common cases; keep as a raw keyword to make progress.
      AstNode keyword("Lean.Tactic.Keyword", "keyword");
      keyword.text = Read_Token().text;
      node.Add_Child(std::move(keyword));
      continue;
    }

    if (Test_Token(":=")) {
      Read_Token();
      AstNode value = Read_Term(0, stop);
      if (!value.Test_Empty()) {
        value.role = "value";
        node.Add_Child(std::move(value));
      }
      continue;
    }

    // A tactic argument may begin with a prefix that is not itself an
    // `Test_ArgumentStart` token: a leading-dot name (`.of_ker`) or a signed
    // term (`-b.map ...`).
    const bool leadingTermArg =
        (Test_Token(".") || Test_Token("-") || Test_Token("+")) &&
        (Get_Token(1).kind == TokenKind::Identifier ||
         Get_Token(1).kind == TokenKind::Keyword ||
         Get_Token(1).kind == TokenKind::Number || Test_Token("(", 1) ||
         Test_Token("{", 1) || Test_Token("[", 1) || Test_Token("\xE2\x9F\xA8", 1));
    if (!Test_ArgumentStart(Get_Token()) && !leadingTermArg) break;
    AstNode argument = Read_Term(0, stop);
    if (argument.Test_Empty()) break;
    argument.role = "argument";
    node.Add_Child(std::move(argument));
  }

  Complete_Node(node, start);
  return node;
}

AstNode Parser::Read_TacticArm(const std::string& role) {
  AstNode node("Lean.Tactic.Body", role);
  if (Test_End()) return node;
  if (Test_Token("\xC2\xB7")) {
    std::size_t start = position_;
    Read_Token();
    AstNode focus("Lean.Tactic.Focus");
    focus.Add_Child(Read_TacticBlock(Get_TokenColumn(Get_Token()), Stop{}));
    Complete_Node(focus, start);
    node.Add_Child(std::move(focus));
    return node;
  }
  if (Get_Token().lineBreakBefore) {
    AstNode block = Read_TacticBlock(Get_TokenColumn(Get_Token()), Stop{});
    node.Add_Child(std::move(block));
  } else {
    AstNode tactic = Read_Tactic(Stop{});
    if (!tactic.Test_Empty()) node.Add_Child(std::move(tactic));
  }
  return node;
}

}  // namespace lean
}  // namespace postprover
