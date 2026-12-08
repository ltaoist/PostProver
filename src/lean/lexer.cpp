#include "lean/lexer.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <unordered_set>

namespace postprover {
namespace lean {
namespace {

std::string ConvertTo_Utf8(char32_t codepoint) {
  std::string out;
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
  return out;
}

char32_t ConvertFrom_Utf8(const std::string& text, std::size_t offset, std::size_t& length) {
  if (offset >= text.size()) {
    length = 0;
    return 0;
  }
  const unsigned char first = static_cast<unsigned char>(text[offset]);
  if (first < 0x80) {
    length = 1;
    return first;
  }
  auto continuation = [&](std::size_t index) -> bool {
    if (offset + index >= text.size()) return false;
    const unsigned char value = static_cast<unsigned char>(text[offset + index]);
    return (value & 0xC0) == 0x80;
  };
  if ((first & 0xE0) == 0xC0 && continuation(1)) {
    length = 2;
    return ((first & 0x1F) << 6) | (static_cast<unsigned char>(text[offset + 1]) & 0x3F);
  }
  if ((first & 0xF0) == 0xE0 && continuation(1) && continuation(2)) {
    length = 3;
    return ((first & 0x0F) << 12) | ((static_cast<unsigned char>(text[offset + 1]) & 0x3F) << 6) |
           (static_cast<unsigned char>(text[offset + 2]) & 0x3F);
  }
  if ((first & 0xF8) == 0xF0 && continuation(1) && continuation(2) && continuation(3)) {
    length = 4;
    return ((first & 0x07) << 18) | ((static_cast<unsigned char>(text[offset + 1]) & 0x3F) << 12) |
           ((static_cast<unsigned char>(text[offset + 2]) & 0x3F) << 6) |
           (static_cast<unsigned char>(text[offset + 3]) & 0x3F);
  }
  length = 1;
  return 0xFFFD;
}

int Get_HexDigitValue(char32_t codepoint) {
  if (codepoint >= '0' && codepoint <= '9') return static_cast<int>(codepoint - '0');
  if (codepoint >= 'a' && codepoint <= 'f') return static_cast<int>(codepoint - 'a' + 10);
  if (codepoint >= 'A' && codepoint <= 'F') return static_cast<int>(codepoint - 'A' + 10);
  return -1;
}

// Lean accepts an apostrophe as a separate token (`'h`) and inside
// identifiers (`h'`).  Only treat it as a character literal when the closing
// quote actually follows the character or escape sequence.
bool Test_CharacterLiteralAhead(const std::string& source, std::size_t offset) {
  std::size_t index = offset + 1;
  if (index >= source.size()) return false;
  unsigned char first = static_cast<unsigned char>(source[index]);
  if (first == '\'' || first == '\n' || first == '\r') return false;
  if (first == '\\') {
    std::size_t limit = std::min(source.size(), index + 12);
    for (std::size_t i = index + 1; i < limit; ++i) {
      if (source[i] == '\'') return true;
      if (source[i] == '\n' || source[i] == '\r') return false;
    }
    return false;
  }
  std::size_t length = 1;
  if ((first & 0x80) == 0) {
    length = 1;
  } else if ((first & 0xE0) == 0xC0) {
    length = 2;
  } else if ((first & 0xF0) == 0xE0) {
    length = 3;
  } else if ((first & 0xF8) == 0xF0) {
    length = 4;
  }
  std::size_t close = index + length;
  return close < source.size() && source[close] == '\'';
}

}  // namespace

bool Test_BigOperatorCodepoint(char32_t codepoint) {
  switch (codepoint) {
    case 0x2211:  // ∑
    case 0x220F:  // ∏
    case 0x2210:  // ∐
    case 0x222B:  // ∫
    case 0x22C3:  // ⋃
    case 0x22C2:  // ⋂
    case 0x2A05:  // ⨅
    case 0x2A06:  // ⨆
    case 0x2A0C:  // ⨌
    case 0x2A0D:  // ⨍
    case 0x2200:  // ∀
    case 0x2203:  // ∃
      return true;
    default:
      return false;
  }
}

bool Test_StructuralBracket(char32_t codepoint) {
  switch (codepoint) {
    case '(':
    case ')':
    case '[':
    case ']':
    case '{':
    case '}':
    case ',':
    case ';':
    case 0x27E8:  // ⟨
    case 0x27E9:  // ⟩
    case 0x27EA:  // ⟪
    case 0x27EB:  // ⟫
    case 0x2983:  // ⦃
    case 0x2984:  // ⦄
    case 0x00AB:  // «
    case 0x00BB:  // »
    case 0x2039:  // ‹
    case 0x203A:  // ›
    case 0x2045:  // ⁅
    case 0x2046:  // ⁆
      return true;
    default:
      return false;
  }
}

bool Test_SymbolCodepoint(char32_t codepoint) {
  if (codepoint < 0x80) {
    switch (codepoint) {
      case '~':
      case '!':
      case '@':
      case '#':
      case '$':
      case '%':
      case '^':
      case '&':
      case '*':
      case '-':
      case '+':
      case '=':
      case '<':
      case '>':
      case '?':
      case '/':
      case '\\':
      case '|':
      case ':':
      case '.':
      case '`':
      case '\'':
        return true;
      default:
        return false;
    }
  }
  if (codepoint == 0x00AC || codepoint == 0x00B7 || codepoint == 0x00D7 || codepoint == 0x00F7) return true;
  if (codepoint >= 0x02B0 && codepoint <= 0x02FF) return true;  // modifier letters, e.g. ˢ in ×ˢ
  if (codepoint >= 0x1D00 && codepoint <= 0x1DBF) return true;  // phonetic extensions, e.g. ᶠ in ∀ᶠ
  if (codepoint >= 0x1D2C && codepoint <= 0x1D6A) return true;  // superscript/subscript letters
  if (codepoint == 0x00B2 || codepoint == 0x00B3 || codepoint == 0x00B9) return true;
  if (codepoint >= 0x2010 && codepoint <= 0x2017) return true;
  if (codepoint == 0x215F) return true;  // ⅟ (fraction numerator one)
  if (codepoint >= 0x2018 && codepoint <= 0x2027) return true;
  if (codepoint >= 0x2030 && codepoint <= 0x2031) return true;
  if (codepoint >= 0x2038 && codepoint <= 0x206F) return true;
  if (codepoint >= 0x2070 && codepoint <= 0x207F) return true;
  if (codepoint >= 0x2190 && codepoint <= 0x21FF) return true;  // arrows
  if (codepoint >= 0x2200 && codepoint <= 0x22FF) return true;  // mathematical operators
  if (codepoint >= 0x2300 && codepoint <= 0x23FF) return true;  // technical symbols
  if (codepoint >= 0x25A0 && codepoint <= 0x25FF) return true;  // geometric shapes
  if (codepoint >= 0x2600 && codepoint <= 0x26FF) return true;  // miscellaneous symbols
  if (codepoint >= 0x2700 && codepoint <= 0x27BF) return true;  // dingbats
  if (codepoint >= 0x27E0 && codepoint <= 0x27FF) return true;  // supplemental arrows
  if (codepoint >= 0x2900 && codepoint <= 0x2AFF) return true;
  if (codepoint >= 0x2B00 && codepoint <= 0x2BFF) return true;
  if (codepoint >= 0x2980 && codepoint <= 0x29FF) return true;  // includes ⦃ ⦄ (handled structurally)
  if (codepoint >= 0x2E00 && codepoint <= 0x2E7F) return true;
  return false;
}

bool Test_IdentifierStart(char32_t codepoint) {
  if (codepoint < 0x80) {
    return (codepoint >= 'a' && codepoint <= 'z') || (codepoint >= 'A' && codepoint <= 'Z') ||
           codepoint == '_';
  }
  if (codepoint == 0x00D7 || codepoint == 0x00F7) return false;
  if (codepoint >= 0x00C0 && codepoint <= 0x02AF) return true;
  if (codepoint >= 0x0370 && codepoint <= 0x1FFF) return true;
  if (codepoint >= 0x2032 && codepoint <= 0x2037) return true;  // primes
  if (codepoint >= 0x2080 && codepoint <= 0x209C) return true;  // subscripts
  if (codepoint >= 0x2100 && codepoint <= 0x214F) return true;  // letterlike symbols ℕ ℝ ℤ
  if (codepoint >= 0x2C00 && codepoint <= 0x2DFF) return true;
  if (codepoint >= 0x2E80 && codepoint <= 0xA4CF) return true;  // CJK and friends
  if (codepoint >= 0xAC00 && codepoint <= 0xD7AF) return true;  // Hangul
  if (codepoint >= 0xF900 && codepoint <= 0xFAFF) return true;
  if (codepoint >= 0xFE30 && codepoint <= 0xFE4F) return true;
  if (codepoint >= 0xFF21 && codepoint <= 0xFF5A) return true;
  if (codepoint >= 0x1D400 && codepoint <= 0x1D7FF) return true;  // math alphanumerics 𝟭 𝔸
  return false;
}

bool Test_IdentifierContinue(char32_t codepoint) {
  if (Test_IdentifierStart(codepoint)) return true;
  if (codepoint >= '0' && codepoint <= '9') return true;
  if (codepoint == '\'' || codepoint == 0x2032) return true;
  if (codepoint == '?') return true;
  if (codepoint >= 0x2080 && codepoint <= 0x209C) return true;
  return false;
}

bool Test_Keyword(const std::string& text) {
  static const std::unordered_set<std::string> keywords = {
      "abbrev",        "axiom",        "builtin_initialize", "by",          "calc",
      "class",         "constant",     "decreasing_by",      "def",         "deriving",
      "do",            "else",         "end",                "example",     "exists",
      "extends",       "for",          "forall",             "from",        "fun",
      "have",          "if",           "import",             "in",          "include",
      "inductive",     "infix",        "infixl",             "infixr",      "initialize",
      "instance",      "let",          "local",              "macro",       "macro_rules",
      "match",         "mutual",       "namespace",          "noncomputable", "notation",
      "notation3",     "omit",         "opaque",             "open",        "partial",
      "postfix",       "prefix",       "private",            "protected",   "return",
      "section",       "set_option",   "show",               "structure",   "suffices",
      "syntax",        "tactic",       "termination_by",     "then",        "theorem",
      "universe",      "unsafe",       "using",              "variable",    "variables",
      "where",         "while",        "with",               "elab",        "elab_rules",
      "export",        "attribute",    "scoped",             "runtime",     "all",
      "mut",           "try",          "catch",              "lemma",       "at",
      "break",         "continue",     "partial",
      "\xCE\xBB",      // λ
      "\xCE\xA0",      // Π
  };
  return keywords.find(text) != keywords.end();
}

Lexer::Lexer(std::string source, std::string path) : source_(std::move(source)), path_(std::move(path)) {}

SourcePosition Lexer::Get_Position() const {
  SourcePosition result;
  result.offset = static_cast<std::uint32_t>(offset_);
  result.line = line_;
  result.column = column_;
  return result;
}

char32_t Lexer::Get_Codepoint(std::size_t byteOffset) const {
  std::size_t length = 0;
  return ConvertFrom_Utf8(source_, offset_ + byteOffset, length);
}

std::size_t Lexer::Get_CodepointLength(char32_t codepoint) const {
  if (codepoint <= 0x7F) return 1;
  if (codepoint <= 0x7FF) return 2;
  if (codepoint <= 0xFFFF) return 3;
  return 4;
}

void Lexer::Move_Codepoint() {
  if (Test_End()) return;
  char32_t codepoint = Get_Codepoint();
  if (codepoint == '\r') {
    ++offset_;
    if (!Test_End() && source_[offset_] == '\n') ++offset_;
    ++line_;
    column_ = 1;
    return;
  }
  if (codepoint == '\n') {
    ++offset_;
    ++line_;
    column_ = 1;
    return;
  }
  std::size_t length = Get_CodepointLength(codepoint);
  if (length == 0 || offset_ + length > source_.size()) length = 1;
  offset_ += length;
  ++column_;
}

void Lexer::Read_Newline() { Move_Codepoint(); }

void Lexer::Add_Diagnostic(const std::string& code, const std::string& message, SourcePosition begin,
                          SourcePosition end) {
  Diagnostic diagnostic;
  diagnostic.severity = Severity::Error;
  diagnostic.code = code;
  diagnostic.message = message;
  diagnostic.file = path_;
  diagnostic.span.begin = begin;
  diagnostic.span.end = end;
  diagnostics_.push_back(std::move(diagnostic));
}

void Lexer::Add_Token(std::vector<Token>& tokens, Token token) {
  token.lineBreakBefore = pendingLineBreak_;
  pendingLineBreak_ = false;
  tokens.push_back(std::move(token));
}

void Lexer::Skip_Whitespace() {
  while (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (codepoint == '\n' || codepoint == '\r') {
      pendingLineBreak_ = true;
      Read_Newline();
      continue;
    }
    if (codepoint == ' ' || codepoint == '\t' || codepoint == '\f' || codepoint == '\v') {
      Move_Codepoint();
      continue;
    }
    if (codepoint == 0x00A0 || codepoint == 0x2028 || codepoint == 0x2029) {
      if (codepoint == 0x2028 || codepoint == 0x2029) pendingLineBreak_ = true;
      Move_Codepoint();
      continue;
    }
    break;
  }
}

void Lexer::Skip_LineComment() {
  // Consumes the leading "--" and the rest of the line, not the newline.
  Move_Codepoint();
  Move_Codepoint();
  while (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (codepoint == '\n' || codepoint == '\r') break;
    Move_Codepoint();
  }
}

bool Lexer::Read_BlockComment(bool documentation, Token& token) {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  Move_Codepoint();  // '/'
  Move_Codepoint();  // '-'
  int depth = 1;
  bool sawNewline = false;
  std::size_t contentStart = offset_;
  std::size_t contentEnd = offset_;
  while (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (codepoint == '/' && Get_Codepoint(1) == '-') {
      ++depth;
      Move_Codepoint();
      Move_Codepoint();
      continue;
    }
    if (codepoint == '-' && Get_Codepoint(1) == '/') {
      contentEnd = offset_;
      --depth;
      Move_Codepoint();
      Move_Codepoint();
      if (depth == 0) break;
      continue;
    }
    if (codepoint == '\n' || codepoint == '\r') sawNewline = true;
    Move_Codepoint();
  }
  if (depth != 0) {
    Add_Diagnostic("lean.lex.unterminated-comment", "unterminated block comment", begin, Get_Position());
  }
  if (sawNewline) pendingLineBreak_ = true;
  if (!documentation) return false;
  token.kind = TokenKind::DocComment;
  token.span.begin = begin;
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = contentEnd >= contentStart ? source_.substr(contentStart, contentEnd - contentStart) : std::string();
  return true;
}

Token Lexer::Read_EscapedIdentifier() {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  Move_Codepoint();  // «
  std::size_t contentStart = offset_;
  while (!Test_End() && Get_Codepoint() != 0x00BB) Move_Codepoint();
  std::size_t contentEnd = offset_;
  if (Test_End()) {
    Add_Diagnostic("lean.lex.unterminated-identifier", "unterminated escaped identifier", begin, Get_Position());
  } else {
    Move_Codepoint();  // »
  }
  Token token;
  token.kind = TokenKind::Identifier;
  token.span.begin = begin;
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = source_.substr(contentStart, contentEnd - contentStart);
  return token;
}

Token Lexer::Read_Identifier() {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  Move_Codepoint();
  while (!Test_End() && Test_IdentifierContinue(Get_Codepoint())) Move_Codepoint();
  std::string text = source_.substr(startOffset, offset_ - startOffset);

  if (text == "r" && (Get_Codepoint() == '"' || Get_Codepoint() == '#')) {
    return Read_RawString(startOffset, begin, text);
  }
  if ((text == "s" || text == "m" || text == "f") && Get_Codepoint() == '!' &&
      Get_Codepoint(Get_CodepointLength('!')) == '"') {
    Move_Codepoint();  // '!'
    return Read_InterpolatedString(startOffset, begin, text + "!");
  }

  Token token;
  token.kind = Test_Keyword(text) ? TokenKind::Keyword : TokenKind::Identifier;
  token.span.begin = begin;
  token.span.end = Get_Position();
  token.text = text;
  token.value = text;
  return token;
}

Token Lexer::Read_RawString(std::size_t startOffset, SourcePosition startPosition, const std::string& prefix) {
  std::size_t hashCount = 0;
  while (Get_Codepoint() == '#') {
    ++hashCount;
    Move_Codepoint();
  }
  Token token;
  token.kind = TokenKind::String;
  token.raw = true;
  token.span.begin = startPosition;
  if (Get_Codepoint() != '"') {
    Add_Diagnostic("lean.lex.raw-string", "expected '\"' after raw string prefix", startPosition, Get_Position());
    token.kind = TokenKind::Error;
    token.span.end = Get_Position();
    token.text = prefix;
    return token;
  }
  Move_Codepoint();  // opening quote
  std::size_t contentStart = offset_;
  std::size_t contentEnd = offset_;
  bool closed = false;
  while (!Test_End()) {
    if (Get_Codepoint() == '"') {
      std::size_t lookahead = Get_CodepointLength('"');
      bool matches = true;
      for (std::size_t i = 0; i < hashCount; ++i) {
        if (Get_Codepoint(lookahead) != '#') {
          matches = false;
          break;
        }
        lookahead += Get_CodepointLength('#');
      }
      if (matches) {
        contentEnd = offset_;
        Move_Codepoint();
        for (std::size_t i = 0; i < hashCount; ++i) Move_Codepoint();
        closed = true;
        break;
      }
    }
    Move_Codepoint();
  }
  if (!closed) {
    contentEnd = offset_;
    Add_Diagnostic("lean.lex.unterminated-string", "unterminated raw string", startPosition, Get_Position());
  }
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = source_.substr(contentStart, contentEnd - contentStart);
  return token;
}

Token Lexer::Read_InterpolatedString(std::size_t startOffset, SourcePosition startPosition,
                                    const std::string& prefix) {
  Token token;
  token.kind = TokenKind::String;
  token.interpolated = true;
  token.span.begin = startPosition;
  Move_Codepoint();  // opening quote
  std::string value;
  bool closed = false;
  while (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (codepoint == '"') {
      Move_Codepoint();
      closed = true;
      break;
    }
    if (codepoint == '\\') {
      Move_Codepoint();
      bool ok = true;
      std::string decoded = ConvertFrom_Escape(codepoint, ok);
      if (!ok) {
        Add_Diagnostic("lean.lex.escape", "invalid escape sequence in string", startPosition, Get_Position());
      }
      value += decoded;
      continue;
    }
    if (codepoint == '{') {
      if (Get_Codepoint(1) == '{') {
        Move_Codepoint();
        Move_Codepoint();
        value.push_back('{');
        continue;
      }
      Move_Codepoint();
      std::size_t holeStart = offset_;
      int depth = 1;
      while (!Test_End()) {
        char32_t inner = Get_Codepoint();
        if (inner == '{') {
          ++depth;
          Move_Codepoint();
          continue;
        }
        if (inner == '}') {
          --depth;
          if (depth == 0) break;
          Move_Codepoint();
          continue;
        }
        if (inner == '"' || inner == '\'') {
          char32_t quote = inner;
          Move_Codepoint();
          while (!Test_End()) {
            char32_t nested = Get_Codepoint();
            if (nested == '\\') {
              Move_Codepoint();
              if (!Test_End()) Move_Codepoint();
              continue;
            }
            if (nested == quote) {
              Move_Codepoint();
              break;
            }
            Move_Codepoint();
          }
          continue;
        }
        Move_Codepoint();
      }
      std::size_t holeEnd = offset_;
      token.holes.push_back(source_.substr(holeStart, holeEnd - holeStart));
      value.push_back('{');
      value += source_.substr(holeStart, holeEnd - holeStart);
      value.push_back('}');
      if (!Test_End() && Get_Codepoint() == '}') Move_Codepoint();
      continue;
    }
    if (codepoint == '}') {
      if (Get_Codepoint(1) == '}') {
        Move_Codepoint();
        Move_Codepoint();
        value.push_back('}');
        continue;
      }
      Move_Codepoint();
      value.push_back('}');
      continue;
    }
    // Copy the raw UTF-8 bytes of this codepoint.
    std::size_t length = Get_CodepointLength(codepoint);
    if (length == 0 || offset_ + length > source_.size()) length = 1;
    value.append(source_, offset_, length);
    Move_Codepoint();
  }
  if (!closed) {
    Add_Diagnostic("lean.lex.unterminated-string", "unterminated interpolated string", startPosition, Get_Position());
  }
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = std::move(value);
  (void)prefix;
  return token;
}

std::string Lexer::ConvertFrom_Escape(char32_t& next, bool& ok) {
  ok = true;
  next = 0;
  if (Test_End()) {
    ok = false;
    return {};
  }
  char32_t codepoint = Get_Codepoint();
  Move_Codepoint();
  switch (codepoint) {
    case 'n': return "\n";
    case 'r': return "\r";
    case 't': return "\t";
    case 'a': return "\a";
    case 'b': return "\b";
    case 'f': return "\f";
    case 'v': return "\v";
    case '\\': return "\\";
    case '"': return "\"";
    case '\'': return "'";
    case '0': return std::string("\0", 1);
    case '\n':
    case '\r':
      return {};
    case 'x': {
      int high = Get_HexDigitValue(Get_Codepoint());
      if (high < 0) {
        ok = false;
        return {};
      }
      Move_Codepoint();
      int low = Get_HexDigitValue(Get_Codepoint());
      if (low < 0) {
        ok = false;
        return {};
      }
      Move_Codepoint();
      return ConvertTo_Utf8(static_cast<char32_t>((high << 4) | low));
    }
    case 'u': {
      if (Get_Codepoint() == '{') {
        Move_Codepoint();
        char32_t value = 0;
        bool any = false;
        while (!Test_End() && Get_Codepoint() != '}') {
          int digit = Get_HexDigitValue(Get_Codepoint());
          if (digit < 0) {
            ok = false;
            break;
          }
          any = true;
          value = value * 16 + static_cast<char32_t>(digit);
          Move_Codepoint();
        }
        if (!Test_End() && Get_Codepoint() == '}') Move_Codepoint();
        if (!any) ok = false;
        return ConvertTo_Utf8(value);
      }
      char32_t value = 0;
      for (int i = 0; i < 4; ++i) {
        int digit = Get_HexDigitValue(Get_Codepoint());
        if (digit < 0) {
          ok = false;
          break;
        }
        value = value * 16 + static_cast<char32_t>(digit);
        Move_Codepoint();
      }
      return ConvertTo_Utf8(value);
    }
    default:
      // Lean accepts escaping most characters as themselves.
      return ConvertTo_Utf8(codepoint);
  }
}

Token Lexer::Read_String() {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  Move_Codepoint();  // opening quote
  std::string value;
  bool closed = false;
  while (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (codepoint == '"') {
      Move_Codepoint();
      closed = true;
      break;
    }
    if (codepoint == '\\') {
      Move_Codepoint();
      bool ok = true;
      std::string decoded = ConvertFrom_Escape(codepoint, ok);
      if (!ok) Add_Diagnostic("lean.lex.escape", "invalid escape sequence in string", begin, Get_Position());
      value += decoded;
      continue;
    }
    std::size_t length = Get_CodepointLength(codepoint);
    if (length == 0 || offset_ + length > source_.size()) length = 1;
    value.append(source_, offset_, length);
    Move_Codepoint();
  }
  if (!closed) {
    Add_Diagnostic("lean.lex.unterminated-string", "unterminated string literal", begin, Get_Position());
  }
  Token token;
  token.kind = TokenKind::String;
  token.span.begin = begin;
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = std::move(value);
  return token;
}

Token Lexer::Read_Character() {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  Move_Codepoint();  // opening quote
  std::string value;
  bool closed = false;
  if (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (codepoint == '\\') {
      Move_Codepoint();
      bool ok = true;
      value = ConvertFrom_Escape(codepoint, ok);
      if (!ok) Add_Diagnostic("lean.lex.escape", "invalid escape sequence in character", begin, Get_Position());
    } else if (codepoint != '\'' && codepoint != '\n' && codepoint != '\r') {
      std::size_t length = Get_CodepointLength(codepoint);
      if (length == 0 || offset_ + length > source_.size()) length = 1;
      value.assign(source_, offset_, length);
      Move_Codepoint();
    }
    if (!Test_End() && Get_Codepoint() == '\'') {
      Move_Codepoint();
      closed = true;
    }
  }
  Token token;
  token.kind = TokenKind::Character;
  token.span.begin = begin;
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = value;
  if (!closed) {
    Add_Diagnostic("lean.lex.unterminated-character", "unterminated character literal", begin, Get_Position());
    token.kind = TokenKind::Error;
  }
  return token;
}

Token Lexer::Read_Number() {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  bool hadBasePrefix = false;
  if (Get_Codepoint() == '0') {
    char32_t next = Get_Codepoint(1);
    if (next == 'x' || next == 'X' || next == 'b' || next == 'B' || next == 'o' || next == 'O') {
      hadBasePrefix = true;
      Move_Codepoint();
      Move_Codepoint();
      while (!Test_End()) {
        char32_t codepoint = Get_Codepoint();
        bool valid = codepoint == '_' || (codepoint >= '0' && codepoint <= '9') ||
                     (codepoint >= 'a' && codepoint <= 'f') || (codepoint >= 'A' && codepoint <= 'F');
        if (!valid) break;
        Move_Codepoint();
      }
    }
  }
  if (!hadBasePrefix) {
    while (!Test_End()) {
      char32_t codepoint = Get_Codepoint();
      if ((codepoint >= '0' && codepoint <= '9') || codepoint == '_') {
        Move_Codepoint();
      } else {
        break;
      }
    }
    if (Get_Codepoint() == '.' && Get_Codepoint(1) >= '0' && Get_Codepoint(1) <= '9') {
      Move_Codepoint();
      while (!Test_End()) {
        char32_t codepoint = Get_Codepoint();
        if ((codepoint >= '0' && codepoint <= '9') || codepoint == '_') Move_Codepoint();
        else break;
      }
    }
    if (Get_Codepoint() == 'e' || Get_Codepoint() == 'E') {
      std::size_t lookahead = 1;
      if (Get_Codepoint(lookahead) == '+' || Get_Codepoint(lookahead) == '-') ++lookahead;
      if (Get_Codepoint(lookahead) >= '0' && Get_Codepoint(lookahead) <= '9') {
        for (std::size_t i = 0; i < lookahead; ++i) Move_Codepoint();
        while (!Test_End()) {
          char32_t codepoint = Get_Codepoint();
          if ((codepoint >= '0' && codepoint <= '9') || codepoint == '_') Move_Codepoint();
          else break;
        }
      }
    }
  }
  Token token;
  token.kind = TokenKind::Number;
  token.span.begin = begin;
  token.span.end = Get_Position();
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = token.text;
  return token;
}

Token Lexer::Read_Symbol() {
  SourcePosition begin = Get_Position();
  std::size_t startOffset = offset_;
  char32_t first = Get_Codepoint();
  if (Test_StructuralBracket(first)) {
    Move_Codepoint();
    Token token;
    token.kind = TokenKind::Symbol;
    token.span.begin = begin;
    token.span.end = Get_Position();
    token.text = source_.substr(startOffset, offset_ - startOffset);
    token.value = token.text;
    return token;
  }

  // A leading `-`/`+` must not merge with a following big operator or
  // quantifier, so `-∑ j, ...` lexes as `-` `∑` rather than one symbol.
  if ((first == '-' || first == '+') && Test_BigOperatorCodepoint(Get_Codepoint(1))) {
    Move_Codepoint();
    Token token;
    token.kind = TokenKind::Symbol;
    token.span.begin = begin;
    token.span.end = Get_Position();
    token.text = source_.substr(startOffset, offset_ - startOffset);
    token.value = token.text;
    return token;
  }

  // Logical negation is a prefix operator; keep it separate from a following
  // quantifier so `¬∀ x, P` lexes as `¬` `∀`.
  if (first == 0x00AC) {    Move_Codepoint();
    Token token;
    token.kind = TokenKind::Symbol;
    token.span.begin = begin;
    token.span.end = Get_Position();
    token.text = source_.substr(startOffset, offset_ - startOffset);
    token.value = token.text;
    return token;
  }

  // An absolute-value bar must stay a single token: `|∑ ...|` would
  // otherwise merge `|` with the following operator symbol.  Keep only the
  // real multi-character operators `||` and `|>`.
  if (first == '|') {
    char32_t second = Get_Codepoint(1);
    if (second != '|' && second != '>') {
      Move_Codepoint();
      Token token;
      token.kind = TokenKind::Symbol;
      token.span.begin = begin;
      token.span.end = Get_Position();
      token.text = "|";
      token.value = token.text;
      return token;
    }
  }
  if (first == 0x2016) {  // ‖
    Move_Codepoint();
    Token token;
    token.kind = TokenKind::Symbol;
    token.span.begin = begin;
    token.span.end = Get_Position();
    token.text = source_.substr(startOffset, offset_ - startOffset);
    token.value = token.text;
    return token;
  }

  if (first == '<' && Get_Codepoint(1) == ';' && Get_Codepoint(2) == '>') {
    Move_Codepoint();
    Move_Codepoint();
    Move_Codepoint();
    Token token;
    token.kind = TokenKind::Symbol;
    token.span.begin = begin;
    token.span.end = Get_Position();
    token.text = "<;>";
    token.value = token.text;
    return token;
  }

  while (!Test_End()) {
    char32_t codepoint = Get_Codepoint();
    if (!Test_SymbolCodepoint(codepoint)) break;
    if (Test_StructuralBracket(codepoint)) break;
    // A `|` closing an absolute value must stay its own token, so it never
    // merges with a preceding symbol (e.g. `⁻¹|`, `√√|`).  `||` and `|>` are
    // handled by the leading-`|` special case above.
    if (codepoint == '|' && first != '|') break;
    // A dot ends an operator so `|>.forall` lexes as `|>` `.forall`; keep
    // ellipses such as `..` and `...` intact.
    if (codepoint == '.' && offset_ > startOffset && source_[offset_ - 1] != '.') break;
    if (codepoint == '-' && Get_Codepoint(1) == '-') break;
    if (codepoint == '/' && Get_Codepoint(1) == '-') break;
    if (codepoint == '-' && Get_Codepoint(1) == '/') break;
    Move_Codepoint();
  }

  Token token;
  token.span.begin = begin;
  token.span.end = Get_Position();
  if (offset_ == startOffset) {
    Add_Diagnostic("lean.lex.unexpected-character", "unexpected character in input", begin, Get_Position());
    Move_Codepoint();
    token.kind = TokenKind::Error;
  } else {
    token.kind = TokenKind::Symbol;
  }
  token.text = source_.substr(startOffset, offset_ - startOffset);
  token.value = token.text;
  return token;
}

std::vector<Token> Lexer::ConvertTo_Token() {
  std::vector<Token> tokens;
  for (;;) {
    Skip_Whitespace();
    if (Test_End()) {
      Token eof;
      eof.kind = TokenKind::EndOfFile;
      eof.span.begin = Get_Position();
      eof.span.end = Get_Position();
      eof.lineBreakBefore = pendingLineBreak_;
      pendingLineBreak_ = false;
      tokens.push_back(std::move(eof));
      break;
    }

    char32_t codepoint = Get_Codepoint();
    if (codepoint == '-' && Get_Codepoint(1) == '-') {
      Skip_LineComment();
      continue;
    }
    if (codepoint == '/' && Get_Codepoint(1) == '-') {
      bool documentation = Get_Codepoint(2) == '-' || Get_Codepoint(2) == '!';
      Token token;
      if (Read_BlockComment(documentation, token)) {
        Add_Token(tokens, std::move(token));
      }
      continue;
    }

    Token token;
    if (codepoint == 0x00AB) {
      token = Read_EscapedIdentifier();
    } else if (codepoint == '"') {
      token = Read_String();
    } else if (codepoint == '\'' && Test_CharacterLiteralAhead(source_, offset_)) {
      token = Read_Character();
    } else if (codepoint >= '0' && codepoint <= '9') {
      token = Read_Number();
    } else if (Test_IdentifierStart(codepoint)) {
      token = Read_Identifier();
    } else {
      token = Read_Symbol();
    }
    Add_Token(tokens, std::move(token));
  }
  return tokens;
}

}  // namespace lean
}  // namespace postprover
