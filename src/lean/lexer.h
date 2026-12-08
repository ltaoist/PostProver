#pragma once

#include <string>
#include <vector>

#include "postprover/api.h"

namespace postprover {
namespace lean {

enum class TokenKind {
  EndOfFile,
  Identifier,
  Keyword,
  Number,
  String,
  Character,
  Symbol,
  DocComment,
  Error,
};

struct Token {
  TokenKind kind = TokenKind::EndOfFile;
  std::string text;
  std::string value;
  SourceSpan span;
  bool lineBreakBefore = false;
  bool interpolated = false;
  bool raw = false;
  std::vector<std::string> holes;

  bool Test_Text(const char* other) const { return text == other; }
  bool Test_Identifier() const { return kind == TokenKind::Identifier; }
  bool Test_Keyword() const { return kind == TokenKind::Keyword; }
  bool Test_Symbol() const { return kind == TokenKind::Symbol; }
};

class Lexer {
 public:
  Lexer(std::string source, std::string path);

  std::vector<Token> ConvertTo_Token();

  const std::vector<Diagnostic>& Get_Diagnostic() const { return diagnostics_; }

 private:
  char32_t Get_Codepoint(std::size_t byteOffset = 0) const;
  std::size_t Get_CodepointLength(char32_t codepoint) const;
  void Move_Codepoint();
  void Read_Newline();
  SourcePosition Get_Position() const;
  bool Test_End() const { return offset_ >= source_.size(); }

  void Skip_Whitespace();
  void Skip_LineComment();
  bool Read_BlockComment(bool documentation, Token& token);
  Token Read_EscapedIdentifier();
  Token Read_Identifier();
  Token Read_RawString(std::size_t startOffset, SourcePosition startPosition, const std::string& prefix);
  Token Read_InterpolatedString(std::size_t startOffset, SourcePosition startPosition, const std::string& prefix);
  Token Read_String();
  Token Read_Character();
  Token Read_Number();
  Token Read_Symbol();
  std::string ConvertFrom_Escape(char32_t& next, bool& ok);

  void Add_Diagnostic(const std::string& code, const std::string& message, SourcePosition begin,
                     SourcePosition end);
  void Add_Token(std::vector<Token>& tokens, Token token);

  std::string source_;
  std::string path_;
  std::size_t offset_ = 0;
  std::uint32_t line_ = 1;
  std::uint32_t column_ = 1;
  bool pendingLineBreak_ = false;
  std::vector<Diagnostic> diagnostics_;
};

bool Test_Keyword(const std::string& text);
bool Test_StructuralBracket(char32_t codepoint);
bool Test_SymbolCodepoint(char32_t codepoint);
bool Test_IdentifierStart(char32_t codepoint);
bool Test_IdentifierContinue(char32_t codepoint);

}  // namespace lean
}  // namespace postprover
