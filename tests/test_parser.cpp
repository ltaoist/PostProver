#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "lean/parser.h"
#include "test_framework.h"

namespace {

using postprover::Diagnostic;
using postprover::ParseResult;
using postprover::Severity;
using postprover::lean::Parser;

ParseResult ConvertFrom_Source(const std::string& source, const std::string& path = "test.lean") {
  Parser parser(path, source, postprover::Options{});
  return parser.ConvertFrom_Source();
}

std::size_t errorCount(const ParseResult& result) {
  std::size_t count = 0;
  for (const auto& diagnostic : result.diagnostics) {
    if (diagnostic.severity == Severity::Error) ++count;
  }
  return count;
}

const postprover::AstNode* childWithRole(const postprover::AstNode& node, const std::string& role) {
  for (const auto& child : node.children) {
    if (child.role == role) return &child;
  }
  return nullptr;
}

std::size_t countRole(const postprover::AstNode& node, const std::string& role) {
  std::size_t count = 0;
  for (const auto& child : node.children) {
    if (child.role == role) ++count;
  }
  return count;
}

const postprover::AstNode* firstWithKind(const postprover::AstNode& node, const std::string& kind) {
  if (node.kind == kind) return &node;
  for (const auto& child : node.children) {
    if (const auto* found = firstWithKind(child, kind)) return found;
  }
  return nullptr;
}

std::string Read_File(const std::string& path) {
  std::ifstream stream(std::filesystem::u8path(path), std::ios::binary);
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  return buffer.str();
}

}  // namespace

TEST(parser_definition) {
  ParseResult result = ConvertFrom_Source("def foo (x : Nat) : Nat := x + 1\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK_EQ(result.ast.children.size(), std::size_t{1});
  const auto& decl = result.ast.children[0];
  CHECK_EQ(decl.kind, std::string("Lean.Decl.Def"));
  const auto* name = childWithRole(decl, "name");
  CHECK(name != nullptr);
  if (name != nullptr) CHECK_EQ(name->text, std::string("foo"));
  CHECK_EQ(countRole(decl, "binder"), std::size_t{1});
  CHECK(childWithRole(decl, "type") != nullptr);
  const auto* body = childWithRole(decl, "body");
  CHECK(body != nullptr);
  if (body != nullptr) CHECK_EQ(body->kind, std::string("Lean.Term.Op"));
}

TEST(parser_theorem_and_tactics) {
  ParseResult result = ConvertFrom_Source("theorem t (n : Nat) : n = n := by\n  rfl\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  const auto& decl = result.ast.children[0];
  CHECK_EQ(decl.kind, std::string("Lean.Decl.Theorem"));
  const auto* body = childWithRole(decl, "body");
  CHECK(body != nullptr && body->kind == "Lean.Term.By");
  const auto* tactics = body != nullptr ? childWithRole(*body, "tactics") : nullptr;
  CHECK(tactics != nullptr && !tactics->children.empty());
}

TEST(parser_inductive) {
  ParseResult result = ConvertFrom_Source(
      "inductive Tree where\n"
      "  | leaf\n"
      "  | node (left : Tree) (right : Tree)\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  const auto& decl = result.ast.children[0];
  CHECK_EQ(decl.kind, std::string("Lean.Decl.Inductive"));
  const auto* body = childWithRole(decl, "body");
  CHECK(body != nullptr);
  if (body != nullptr) CHECK_EQ(countRole(*body, "constructor"), std::size_t{2});
}

TEST(parser_structure) {
  ParseResult result = ConvertFrom_Source(
      "structure Point where\n"
      "  x : Nat\n"
      "  y : Nat := 0\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  const auto& decl = result.ast.children[0];
  CHECK_EQ(decl.kind, std::string("Lean.Decl.Structure"));
  const auto* body = childWithRole(decl, "body");
  CHECK(body != nullptr);
  if (body != nullptr) CHECK_EQ(countRole(*body, "field"), std::size_t{2});
}

TEST(parser_match_and_equations) {
  ParseResult result = ConvertFrom_Source(
      "def f (n : Nat) : Nat :=\n"
      "  match n with\n"
      "  | 0 => 0\n"
      "  | k + 1 => k\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  const auto& decl = result.ast.children[0];
  CHECK(firstWithKind(decl, "Lean.Term.Match") != nullptr);
}

TEST(parser_do_block) {
  ParseResult result = ConvertFrom_Source(
      "def g : IO Nat := do\n"
      "  let mut x := 0\n"
      "  if x > 0 then\n"
      "    x := x - 1\n"
      "  return x\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK(firstWithKind(result.ast, "Lean.Term.Do") != nullptr);
  CHECK(firstWithKind(result.ast, "Lean.Do.Let") != nullptr);
  CHECK(firstWithKind(result.ast, "Lean.Do.If") != nullptr);
}

TEST(parser_calc) {
  ParseResult result = ConvertFrom_Source(
      "theorem c (a b : Nat) (h : a = b) : a = b := by\n"
      "  calc\n"
      "    a = b := h\n"
      "    _ = b := h\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK(firstWithKind(result.ast, "Lean.Term.Calc") != nullptr);
}

TEST(parser_hash_commands) {
  ParseResult result = ConvertFrom_Source("#check Nat.add\n#eval 1 + 2\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK_EQ(result.ast.children.size(), std::size_t{2});
  CHECK_EQ(result.ast.children[0].kind, std::string("Lean.Command.Hash"));
  CHECK_EQ(result.ast.children[0].text, std::string("#check"));
}

TEST(parser_notation_registration) {
  ParseResult result = ConvertFrom_Source(
      "infixl:65 \" <+> \" => Nat.add\n"
      "def value : Nat := 1 <+> 2\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK_EQ(result.ast.children.size(), std::size_t{2});
  const auto& value = result.ast.children[1];
  const auto* body = childWithRole(value, "body");
  CHECK(body != nullptr);
  if (body != nullptr) CHECK_EQ(body->kind, std::string("Lean.Term.Op"));
}

TEST(parser_reports_errors) {
  ParseResult result = ConvertFrom_Source("def broken : Nat :=\n");
  CHECK(!result.ok);
  CHECK(errorCount(result) >= std::size_t{1});
}

TEST(parser_tactic_groups_and_rcases_alternatives) {
  ParseResult result = ConvertFrom_Source(
      "theorem t (r : Nat) : True := by\n"
      "  rcases r with r | u\n"
      "  · cases r <;> first | rfl | (rename_i b; cases b <;> rfl)\n"
      "  all_goals rfl\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK(firstWithKind(result.ast, "Lean.Tactic.Group") != nullptr);
}

TEST(parser_tactic_config_and_parenthesized_arguments) {
  ParseResult result = ConvertFrom_Source(
      "theorem t (a : Nat) : a = a := by\n"
      "  simp (config := { contextual := true })\n"
      "  exact (Nat.succ a).injective (congrArg Nat.succ rfl)\n"
      "  exact (by rfl)\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
}

TEST(parser_big_operators_and_sigma) {
  ParseResult result = ConvertFrom_Source(
      "def s : Nat := ∑ i in Finset.range 3, i\n"
      "def p : Nat := ∏ i, i\n"
      "def t : Nat := ∑' i, i\n"
      "def a : Nat := |∑ i, i|\n"
      "def sg : Type := Σ' n : Nat, Fin n\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK(firstWithKind(result.ast, "Lean.Term.BigOp") != nullptr);
}

TEST(parser_open_in_and_hash_collection) {
  ParseResult result = ConvertFrom_Source(
      "open Classical in\n"
      "def x : Nat := 1\n"
      "#check #{1, 2}\n"
      "example : ∃! n : Nat, n = 1 := ⟨1, rfl, fun _ _ => rfl⟩\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
}

TEST(parser_struct_update_and_nomatch) {
  ParseResult result = ConvertFrom_Source(
      "structure S where\n"
      "  x : Nat\n"
      "def update (s : S) : S := { s with x := 1 }\n"
      "def absurd (e : Empty) : Nat := nomatch e\n");
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK(firstWithKind(result.ast, "Lean.Term.StructUpdate") != nullptr);
  CHECK(firstWithKind(result.ast, "Lean.Term.NoMatch") != nullptr);
}

TEST(parser_mathlib_style_syntax) {
  ParseResult result = ConvertFrom_Source(
      "def tupleFun : Nat × Nat → Nat := fun (q, u) ↦ q\n"
      "def bracketPair (z g : ℕ) : ℕ := ⁅z, g⁆\n"
      "noncomputable def integral (s : Set ℝ) : ℝ := ∫⁻ w in s, 1\n"
      "def boldOne : ℕ := 𝟭\n"
      "def withHave : Nat := have h (z : Nat) t := z; h 1 2\n"
      "structure Point where\n"
      "  x : Nat\n"
      "  y : Nat\n");
  for (const auto& diagnostic : result.diagnostics) {
    if (diagnostic.severity == Severity::Error) {
      std::cerr << diagnostic.span.begin.line << ' ' << diagnostic.code << ": "
                << diagnostic.message << '\n';
    }
  }
  CHECK_EQ(errorCount(result), std::size_t{0});
  CHECK(firstWithKind(result.ast, "Lean.Term.BigOp") != nullptr);
  CHECK(firstWithKind(result.ast, "Lean.Term.BracketPair") != nullptr);
}

TEST(parser_recovers_after_broken_command) {
  ParseResult result = ConvertFrom_Source(
      "def broken (x : Nat) : Nat := (⟨x, ⟩\n"
      "def after : Nat := 1\n");
  CHECK(errorCount(result) >= 1);
  std::size_t definitions = 0;
  std::vector<const postprover::AstNode*> pending{&result.ast};
  while (!pending.empty()) {
    const postprover::AstNode* node = pending.back();
    pending.pop_back();
    if (node->kind == "Lean.Decl.Def") ++definitions;
    for (const auto& child : node->children) pending.push_back(&child);
  }
  CHECK_EQ(definitions, std::size_t{2});
}

TEST(parser_lenient_downgrades_syntax_errors) {
  postprover::Options options;
  options.emplace_back("lenient", "true");
  Parser parser("lenient.lean", "def broken : Nat := (⟨1, ⟩\n", options);
  ParseResult result = parser.ConvertFrom_Source();
  CHECK_EQ(errorCount(result), std::size_t{0});
  std::size_t warnings = 0;
  for (const auto& diagnostic : result.diagnostics) {
    if (diagnostic.severity == Severity::Warning) ++warnings;
  }
  CHECK(warnings >= 1);
}

TEST(parser_extended_mathlib_syntax) {
  const std::vector<std::string> sources = {
      "example : True := by\n  simpa using congr(√(ideleAbs $((Units.unitary_eq.ge h).1)))\n",
      "example : True := congr(diagonal $(by aesop))\n",
      "example : True := (congrFun (by apply eq <;> simp (disch := fun_prop) [e, ← r, -m]; "
      "ring) : ∀ z, True)\n",
      "example : True := by\n  first | rfl | (match_scalars; qify; grind)\n",
      "example : True := by\n  simpa [a] using g.changeLevel dvd_rfl\n",
      "example : True := (0 : ¬∀ y, y = y)\n",
      "example : True := (0 : ∀ᵐ x ∂μ, x ∈ S)\n",
      "example : True := (h : ⟪u a, u b⟫_ℂ = f a)\n",
      "example : True := by\n  obtain ⟨p, q⟩ | ⟨p, q⟩ := o\n",
      "example : True := by\n  split <;> [nth_rw 1 3 [← h]; simp]\n"
      "  <;> [use top; use bot] <;> rw [h] at * <;> tauto\n",
      "example : True := by\n"
      "  have R w : fderiv ℂ (ofSection r _ <| ψ ·) (b, 0)\n"
      "      (i (fderiv ℂ (f.torus · |>.Q ((f.torus b).Q.symm w)) b v)) = L (i w) (v, 0) := by "
      "trivial\n",
      "example : True := fun γ h@⟨_, e⟩ δ k@⟨_, d⟩ g g' => x\n",
      "example : True := by\n"
      "  have h : a = c := calc\n"
      "    a = b := by trivial\n"
      "    _ = c := by trivial\n"
      "  trivial\n",
      "example : True := by\n  calc a ≤ b := by trivial\n    _ ≤ c := by trivial\n",
      "example : True := ⟨{H.choose with}, {H.choose_spec with}⟩\n",
      "example : True := ({ toFun := fun x => match x with | .inl _ => 0 | .inr _ => 1, "
      "invFun := id } : True)\n",
      "example : True := ({ toFun := fun x => match x with | .inl _ => 0 | .inr _ => 1, "
      "left_inv := fun x => by rcases x with a | b <;> rfl } : True)\n",
      "variable [reduction (i) : IsReduced (W i).left]\n",
  };
  for (const auto& source : sources) {
    ParseResult result = ConvertFrom_Source(source, "extended.lean");
    CHECK_EQ(errorCount(result), std::size_t{0});
  }
}

TEST(parser_samples) {
#ifdef POSTPROVER_SOURCE_DIR
  const std::string root = POSTPROVER_SOURCE_DIR;
  const std::vector<std::string> samples = {
      "/math/primes-5000-5020/Statement.lean",
      "/math/primes-5000-5020/Solution.lean",
      "/math/pythagoras/Statement.lean",
      "/math/pythagoras/Solution.lean"};
  for (const auto& sample : samples) {
    const std::string path = root + sample;
    const std::string source = Read_File(path);
    CHECK(!source.empty());
    if (source.empty()) continue;
    ParseResult result = ConvertFrom_Source(source, path);
    for (const auto& diagnostic : result.diagnostics) {
      if (diagnostic.severity == Severity::Error) {
        std::cerr << sample << ':' << diagnostic.span.begin.line << ' ' << diagnostic.code << ": "
                  << diagnostic.message << '\n';
      }
    }
    CHECK_EQ(errorCount(result), std::size_t{0});
    CHECK(!result.ast.children.empty());
  }
#endif
}

// Temporary iteration harness: set PP_REPRO to a Lean file to see all
// diagnostics for that file.  Not part of the normal test suite.
TEST(parser_repro_env) {
  const char* path = std::getenv("PP_REPRO");
  if (path == nullptr) return;
  const std::string source = Read_File(path);
  ParseResult result = ConvertFrom_Source(source, path);
  for (const auto& diagnostic : result.diagnostics) {
    std::cerr << path << ':' << diagnostic.span.begin.line << ':'
              << diagnostic.span.begin.column << ' ' << diagnostic.code << ": "
              << diagnostic.message << '\n';
  }
  CHECK_EQ(errorCount(result), std::size_t{0});
}

