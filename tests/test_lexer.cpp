#include "lean/lexer.h"
#include "test_framework.h"

namespace {

using postprover::lean::Lexer;
using postprover::lean::Token;
using postprover::lean::TokenKind;

std::vector<Token> lexAll(const std::string& source) {
  Lexer lexer(source, "test.lean");
  std::vector<Token> tokens = lexer.ConvertTo_Token();
  if (!tokens.empty()) tokens.pop_back();  // EndOfFile
  return tokens;
}

}  // namespace

TEST(lexer_keywords_and_identifiers) {
  std::vector<Token> tokens = lexAll("def foo := 42");
  CHECK_EQ(tokens.size(), std::size_t{4});
  CHECK(tokens[0].kind == TokenKind::Keyword);
  CHECK_EQ(tokens[0].text, std::string("def"));
  CHECK(tokens[1].kind == TokenKind::Identifier);
  CHECK_EQ(tokens[1].text, std::string("foo"));
  CHECK_EQ(tokens[2].text, std::string(":="));
  CHECK(tokens[3].kind == TokenKind::Number);
  CHECK_EQ(tokens[3].text, std::string("42"));
}

TEST(lexer_unicode) {
  std::vector<Token> tokens = lexAll("theorem αβ : ∀ x, x = x");
  CHECK_EQ(tokens.size(), std::size_t{9});
  CHECK_EQ(tokens[1].text, std::string("αβ"));
  CHECK_EQ(tokens[3].text, std::string("∀"));
  CHECK(tokens[3].kind == TokenKind::Symbol);
  CHECK_EQ(tokens[8].text, std::string("x"));
}

TEST(lexer_numbers) {
  std::vector<Token> tokens = lexAll("0xFF 1.5e-3 0b1010 1_000");
  CHECK_EQ(tokens.size(), std::size_t{4});
  CHECK_EQ(tokens[0].text, std::string("0xFF"));
  CHECK_EQ(tokens[1].text, std::string("1.5e-3"));
  CHECK_EQ(tokens[2].text, std::string("0b1010"));
  CHECK_EQ(tokens[3].text, std::string("1_000"));
}

TEST(lexer_strings_and_characters) {
  std::vector<Token> tokens = lexAll("\"a\\n\" 'x' r\"a\\b\"");
  CHECK_EQ(tokens.size(), std::size_t{3});
  CHECK(tokens[0].kind == TokenKind::String);
  CHECK_EQ(tokens[0].value, std::string("a\n"));
  CHECK(tokens[1].kind == TokenKind::Character);
  CHECK_EQ(tokens[1].value, std::string("x"));
  CHECK(tokens[2].kind == TokenKind::String);
  CHECK(tokens[2].raw);
  CHECK_EQ(tokens[2].value, std::string("a\\b"));
}

TEST(lexer_interpolated_string) {
  std::vector<Token> tokens = lexAll("s!\"hi {name}!\"");
  CHECK_EQ(tokens.size(), std::size_t{1});
  CHECK(tokens[0].interpolated);
  CHECK_EQ(tokens[0].holes.size(), std::size_t{1});
  CHECK_EQ(tokens[0].holes[0], std::string("name"));
}

TEST(lexer_comments) {
  std::vector<Token> tokens = lexAll("-- line\n/- outer /- inner -/ still -/\ndef x := 1");
  CHECK_EQ(tokens.size(), std::size_t{4});
  CHECK_EQ(tokens[0].text, std::string("def"));
}

TEST(lexer_doc_comments) {
  std::vector<Token> tokens = lexAll("/-- doc -/\ndef x := 1");
  CHECK(tokens.size() >= 1);
  CHECK(tokens[0].kind == TokenKind::DocComment);
  CHECK_EQ(tokens[1].text, std::string("def"));
}
