#pragma once

#include <map>
#include <string>
#include <vector>

#include "lean/lexer.h"
#include "postprover/api.h"

namespace postprover {
namespace lean {

class Parser {
 public:
  Parser(std::string path, std::string source, Options options);

  ParseResult ConvertFrom_Source();

 private:
  struct Stop {
    int minColumn = 0;  // 0 disables the layout based stop
    bool inclusive = false;
    std::vector<std::string> terminators;
    // When true, a line that begins with an infix operator does not trigger a
    // layout stop (e.g. a binder type `Nat` continued by `→ Nat` next line).
    bool allowInfixContinuation = false;
  };

  enum class Associativity { Left, Right, NonAssoc };

  struct OperatorInfo {
    int precedence = 50;
    Associativity associativity = Associativity::Left;
    int arity = 2;
  };

  // ---- token helpers -------------------------------------------------
  const Token& Get_Token(std::size_t lookahead = 0) const;
  bool Test_Token(const std::string& text, std::size_t lookahead = 0) const;
  bool Test_TokenKind(TokenKind kind, std::size_t lookahead = 0) const;
  bool Test_End() const;
  Token Read_Token();
  bool Read_TokenIf(const std::string& text);
  bool Read_RequiredToken(const std::string& text, const std::string& code, const std::string& message);
  void Skip_To_ClosingBracket(const std::string& close);
  bool Test_Stop(const Stop& stop, std::size_t lookahead = 0) const;
  bool Test_TextTerminator(const Stop& stop, std::size_t lookahead = 0) const;
  bool Test_LayoutBoundary(const Stop& stop, std::size_t lookahead = 0) const;
  bool Test_LineDedent(int column) const;
  bool Test_AbsoluteBarStart() const;
  int Get_TokenColumn(const Token& token) const;
  // Layout column of the physical line that `startToken` belongs to.  A
  // declaration that begins mid-line (e.g. after `open ... in`) should align
  // with the start of that line so continuation lines are not read as dedents.
  int Get_DeclarationColumn(std::size_t startToken) const;

  // ---- diagnostics / nodes ------------------------------------------
  void Write_Error(const Token& token, const std::string& code, const std::string& message);
  void Write_Warning(const Token& token, const std::string& code, const std::string& message);
  AstNode New_Node(const std::string& kind);
  void Complete_Node(AstNode& node, std::size_t startToken);
  void Add_Trivia(AstNode& node, const std::string& doc, const std::vector<AstNode>& attributes,
                    const std::vector<std::string>& modifiers);
  bool Test_CommandStart(const Token& token) const;
  void Move_NextCommand(std::size_t commandColumn);
  bool Test_Modifier(const std::string& text) const;

  // ---- trivia --------------------------------------------------------
  void Read_Trivia(std::string& doc, std::vector<AstNode>& attributes,
                     std::vector<std::string>& modifiers);
  AstNode Read_Attribute();
  AstNode Read_AttributeBody(bool atSign);
  AstNode Read_NameNode(const std::string& role);
  std::string Read_NameText();

  // ---- commands ------------------------------------------------------
  AstNode ConvertFrom_SourceFile();
  AstNode Read_Command();
  AstNode Read_Import();
  AstNode Read_Namespace(bool isSection);
  AstNode Read_Open(bool isExport);
  AstNode Read_Variable();
  AstNode Read_Universe();
  AstNode Read_SetOption();
  AstNode Read_AttributeCommand();
  AstNode Read_IncludeOmit(const std::string& keyword);
  AstNode Read_Mutual();
  AstNode Read_DerivingCommand();
  AstNode Read_Initialize();
  AstNode Read_HashCommand();
  AstNode Read_NotationCommand();
  AstNode Read_BalancedBlock(const std::string& role);
  std::string Read_RawText(int column, const std::vector<std::string>& extraTerminators = {});
  AstNode Read_Declaration(const std::vector<std::string>& modifiers,
                           const std::vector<AstNode>& attributes, std::size_t startToken);
  AstNode Read_Definition(const std::string& kind, const std::string& keyword,
                              const std::vector<std::string>& modifiers,
                              const std::vector<AstNode>& attributes, std::size_t startToken);
  AstNode Read_Structure(bool isClass, const std::vector<std::string>& modifiers,
                             const std::vector<AstNode>& attributes, std::size_t startToken);
  AstNode Read_Inductive(const std::vector<std::string>& modifiers,
                         const std::vector<AstNode>& attributes, std::size_t startToken);
  AstNode Read_WhereBlock(int parentColumn);
  AstNode Read_StructureField(int parentColumn);
  AstNode Read_InstanceField(int parentColumn);
  AstNode Read_ConstructorList(int parentColumn);
  AstNode Read_Field();
  AstNode Read_Constructor();
  AstNode Read_EquationList(int declarationColumn);
  AstNode Read_DerivingClause();
  AstNode Read_BinderGroup();
  AstNode Read_BareBinder(bool allowType);
  bool Test_BinderGroupStart(std::size_t lookahead = 0) const;
  void Read_UniverseParameter(AstNode& node);
  void Read_PostDeclarationClause(AstNode& node, int declarationColumn);

  // ---- terms ---------------------------------------------------------
  AstNode Read_Term(int minimumPrecedence, const Stop& stop);
  AstNode Read_Prefix(const Stop& stop);
  AstNode Read_Atom(const Stop& stop);
  AstNode Read_NameTerm();
  AstNode Read_Parenthesized(const Stop& stop);
  AstNode Read_Argument(const Stop& stop);
  AstNode Read_NamedArgument(const Stop& stop);
  AstNode Read_Brace(const Stop& stop);
  AstNode Read_ImplicitArgument(const Stop& stop, bool strict);
  AstNode Read_CollectionBrace(const Stop& stop);
  AstNode Read_BigOperator(const std::string& symbol, const Stop& stop);
  AstNode Read_Sigma(const Stop& stop);
  AstNode Read_AbsoluteValue(const Stop& stop);
  AstNode Read_UniverseLevels();
  AstNode Read_DotName(const std::string& kind, const std::string& role);
  bool Test_BinderRelation(const std::string& text) const;
  AstNode Read_ListLiteral(const Stop& stop, bool arrayLiteral);
  AstNode Read_AnonymousConstructor(const Stop& stop);
  AstNode Read_BracketPair(const Stop& stop);
  AstNode Read_Function(const Stop& stop);
  AstNode Read_Forall(const Stop& stop, bool exists);
  AstNode Read_Let(const Stop& stop);
  AstNode Read_If(const Stop& stop);
  AstNode Read_Match(const Stop& stop);
  AstNode Read_Do(const Stop& stop);
  AstNode Read_DoStatement(int blockColumn);
  AstNode Read_DoBlock(int blockColumn, const std::vector<std::string>& extraTerminators);
  AstNode Read_By(const Stop& stop);
  AstNode Read_Have(const Stop& stop, bool termBody);
  AstNode Read_Show(const Stop& stop, bool termBody);
  AstNode Read_Suffices(const Stop& stop, bool termBody);
  AstNode Read_Calc(const Stop& stop);
  AstNode Read_Quotation(const Stop& stop);
  AstNode Read_Hole();
  AstNode New_Application(AstNode function, AstNode argument);
  bool Test_ArgumentStart(const Token& token) const;
  bool Test_BraceField() const;

  // ---- patterns ------------------------------------------------------
  AstNode Read_Pattern(int minimumPrecedence, const Stop& stop);
  AstNode Read_PatternAtom(const Stop& stop);
  AstNode Read_PatternArgument(const Stop& stop);
  AstNode Read_PatternParenthesized(const Stop& stop);

  // ---- tactics -------------------------------------------------------
  AstNode Read_TacticBlock(int blockColumn, const Stop& outer);
  AstNode Read_Tactic(const Stop& outer);
  AstNode Read_TacticTail(const std::string& name, int tacticColumn);
  bool Test_TacticConfig() const;
  AstNode Read_TacticArm(const std::string& role);
  AstNode Read_MatchArm(int armColumn, bool doStyle, const Stop& outer);

  // ---- operators -----------------------------------------------------
  void Register_BuiltinOperator();
  void Register_Operator(const std::string& symbol, int precedence, Associativity associativity,
                        int arity);
  bool Find_Operator(const std::string& symbol, OperatorInfo& info) const;

  std::string path_;
  std::string source_;
  Options options_;
  std::vector<Token> tokens_;
  std::size_t position_ = 0;
  Token eof_;
  std::vector<Diagnostic> diagnostics_;
  std::map<std::string, OperatorInfo> operators_;
  std::string pendingDoc_;
  bool strict_ = false;
  bool lenient_ = false;
  bool absoluteBarDisabled_ = false;
};

}  // namespace lean
}  // namespace postprover
