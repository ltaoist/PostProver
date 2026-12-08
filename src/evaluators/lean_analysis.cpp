#include "evaluators/lean_analysis.h"

#include <algorithm>

namespace postprover {
namespace {

std::string Join_Namespace(const std::vector<std::string>& segments) {
  std::string out;
  for (const auto& segment : segments) {
    if (segment.empty()) continue;
    if (!out.empty()) out.push_back('.');
    out += segment;
  }
  return out;
}

std::string Get_ChildText(const AstNodeView& node, const std::string& role) {
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    const AstNodeView child = node.Get_Child(index);
    if (child.Get_Role() == role) return child.Get_Text();
  }
  return {};
}

void Walk_File(const AstNodeView& node, std::vector<std::string>& ns,
               std::set<std::string>& seenNamespaces, LeanFileAnalysis& out) {
  const std::string kind = node.Get_Kind();
  if (kind == "Lean.Command.Import") {
    const std::size_t count = node.Get_ChildCount();
    for (std::size_t index = 0; index < count; ++index) {
      const AstNodeView child = node.Get_Child(index);
      if (child.Get_Role() != "module") continue;
      const std::string module = child.Get_Text();
      if (!module.empty()) out.imports.push_back(module);
    }
    return;
  }
  if (kind == "Lean.Command.Namespace") {
    const std::string name = Get_ChildText(node, "name");
    if (!name.empty()) {
      ns.push_back(name);
      seenNamespaces.insert(Join_Namespace(ns));
    }
    const std::size_t count = node.Get_ChildCount();
    for (std::size_t index = 0; index < count; ++index) {
      const AstNodeView child = node.Get_Child(index);
      if (child.Get_Role() == "body") Walk_File(child, ns, seenNamespaces, out);
    }
    if (!name.empty()) ns.pop_back();
    return;
  }
  if (kind == "Lean.Command.Variable") {
    const std::size_t count = node.Get_ChildCount();
    for (std::size_t index = 0; index < count; ++index) {
      const AstNodeView binder = node.Get_Child(index);
      if (binder.Get_Role() != "binder") continue;
      const std::size_t names = binder.Get_ChildCount();
      for (std::size_t nameIndex = 0; nameIndex < names; ++nameIndex) {
        const AstNodeView name = binder.Get_Child(nameIndex);
        if (name.Get_Role() == "name" && !name.Get_Text().empty()) {
          out.variables.push_back(name.Get_Text());
        }
      }
    }
    return;
  }
  if (kind.rfind("Lean.Decl.", 0) == 0) {
    const std::string name = Get_ChildText(node, "name");
    if (!name.empty()) {
      LeanDeclarationInfo info;
      // `lemma Data.foo` / `lemma New.grh`: the short name is only the part
      // after the last dot, matching how Lean refers to it when the namespace
      // is opened.
      const std::size_t dot = name.rfind('.');
      info.name = (dot == std::string::npos) ? name : name.substr(dot + 1);
      info.ns = Join_Namespace(ns);
      info.fullName = info.ns.empty() ? name : info.ns + "." + name;
      info.kind = kind;
      info.span = node.Get_Span();
      info.objectId = node.Get_ObjectId();
      out.declarations.push_back(std::move(info));
    }
    return;
  }
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    Walk_File(node.Get_Child(index), ns, seenNamespaces, out);
  }
}

void Collect_Names(const AstNodeView& node, std::vector<std::string>& out) {
  if (node.Get_Kind() == "Lean.Term.Name") {
    const std::string text = node.Get_Text();
    if (!text.empty() && text.front() != '.' && text != "_root_") out.push_back(text);
  }
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    Collect_Names(node.Get_Child(index), out);
  }
}

bool Test_BindingTactic(const std::string& name) {
  static const std::set<std::string> tactics = {
      "intro", "rintro", "obtain", "rcases", "cases", "cases'", "induction", "induction'",
      "set", "let", "have", "choose", "generalize", "by_cases", "by_contra", "rename",
      "rename_i", "next", "case", "interval_cases", "fin_cases", "revert", "clear", "subst",
      "replace", "fun_cases", "lift", "peel", "use", "split",
  };
  return tactics.find(name) != tactics.end();
}

void Collect_NameTexts(const AstNodeView& node, std::set<std::string>& out) {
  const std::string kind = node.Get_Kind();
  if (kind == "Lean.Term.Name" || kind == "Lean.Pattern.Name" || kind == "Lean.Name") {
    const std::string text = node.Get_Text();
    if (!text.empty() && text.front() != '.' && text != "_root_") out.insert(text);
  }
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    Collect_NameTexts(node.Get_Child(index), out);
  }
}

void Collect_BinderChildren(const AstNodeView& node, std::set<std::string>& out) {
  bool anyName = false;
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    const AstNodeView child = node.Get_Child(index);
    if (child.Get_Role() != "name") continue;
    const std::string text = child.Get_Text();
    if (text.empty()) continue;
    out.insert(text);
    anyName = true;
  }
  if (node.Get_Kind() == "Lean.Term.Have" && !anyName) out.insert("this");
}

// Walks a declaration and records locally bound names.  Only the binding
// positions of a tactic are inspected, so references inside its proof arms are
// still treated as real references.
void Walk_BoundNames(const AstNodeView& node, std::set<std::string>& out) {
  const std::string kind = node.Get_Kind();
  if (kind == "Lean.Pattern.Name") {
    const std::string text = node.Get_Text();
    if (!text.empty() && text.front() != '.' && text != "_root_") out.insert(text);
  }
  if (kind == "Lean.Binder" || kind == "Lean.Term.Let" || kind == "Lean.Term.Have") {
    Collect_BinderChildren(node, out);
  }
  if (kind == "Lean.Tactic" && Test_BindingTactic(node.Get_Text())) {
    const std::string& tacticName = node.Get_Text();
    // Tactic-mode `have` without an explicit name binds the hypothesis as
    // `this`, exactly like the term-level anonymous `have`.
    if (tacticName == "have" || tacticName == "haveI") out.insert("this");
    const std::size_t count = node.Get_ChildCount();
    for (std::size_t index = 0; index < count; ++index) {
      const AstNodeView child = node.Get_Child(index);
      const std::string& role = child.Get_Role();
      if (role == "argument" || role == "pattern" || role == "tag" || role == "binder" ||
          role == "name") {
        Collect_NameTexts(child, out);
      }
    }
  }
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    Walk_BoundNames(node.Get_Child(index), out);
  }
}

}  // namespace

std::string Get_LeanKindSuffix(const std::string& kind) {
  const std::size_t dot = kind.rfind('.');
  return dot == std::string::npos ? kind : kind.substr(dot + 1);
}

LeanFileAnalysis Analyze_LeanFile(const AstNodeView& root) {
  LeanFileAnalysis analysis;
  std::vector<std::string> ns;
  std::set<std::string> seenNamespaces;
  Walk_File(root, ns, seenNamespaces, analysis);
  analysis.namespaces.assign(seenNamespaces.begin(), seenNamespaces.end());
  std::sort(analysis.namespaces.begin(), analysis.namespaces.end());
  return analysis;
}

std::vector<std::string> Collect_LeanReferences(const AstNodeView& declaration) {
  std::vector<std::string> references;
  const std::size_t count = declaration.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    const AstNodeView child = declaration.Get_Child(index);
    // The declaration's own name is not a reference.
    if (child.Get_Role() == "name") continue;
    Collect_Names(child, references);
  }
  return references;
}

std::vector<std::string> Collect_LeanReferencesIn(const AstNodeView& declaration,
                                                 const std::string& role) {
  std::vector<std::string> references;
  const std::size_t count = declaration.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    const AstNodeView child = declaration.Get_Child(index);
    if (child.Get_Role() != role) continue;
    Collect_Names(child, references);
  }
  return references;
}

std::set<std::string> Collect_LeanBoundNames(const AstNodeView& declaration) {
  std::set<std::string> names;
  Walk_BoundNames(declaration, names);
  return names;
}

bool Test_LeanBuiltinName(const std::string& name) {
  // Builtin constants, core constructors/eliminators and Lean's own syntax
  // keywords.  None of them can be a project declaration reference.
  static const std::set<std::string> builtins = {
      // Sorts and core types
      "Prop", "Type", "Sort", "True", "False", "Unit", "PUnit", "Empty", "PEmpty",
      "Bool", "Nat", "Int", "Int8", "Int16", "Int32", "Int64", "UInt8", "UInt16",
      "UInt32", "UInt64", "USize", "Float", "Float32", "String", "Char", "Option",
      "List", "Array", "Fin", "Subtype", "Sigma", "PSigma", "Prod", "Sum", "Eq", "HEq",
      "Iff", "And", "Or", "Not", "Exists", "Nonempty", "ULift", "PLift", "Decidable",
      "DecidableEq", "Inhabited", "Singleton", "Subsingleton", "Classical", "Quot",
      "Quotient", "WellFounded", "Acc", "sizeOf", "Thunk", "Task", "IO",
      // Core terms / lemmas
      "rfl", "id", "decide", "trivial", "propext", "funext", "congr", "congrArg",
      "congrFun", "inferInstance", "inferInstanceAs", "toString", "repr",
      "OfNat.ofNat", "OfScientific.ofScientific", "Classical.choice", "Classical.em",
      "Classical.decEq", "Eq.refl", "Eq.symm", "Eq.trans", "Eq.mp", "Eq.mpr",
      "Eq.ndrec", "Eq.rec", "HEq.refl", "Iff.mp", "Iff.mpr", "Iff.intro",
      "And.intro", "And.left", "And.right", "And.elim", "Or.inl", "Or.inr",
      "Or.elim", "Exists.intro", "Exists.elim", "True.intro", "False.elim",
      "Not.elim", "Decidable.isTrue", "Decidable.isFalse", "Quot.mk", "Quot.sound",
      "absurd", "byContradiction", "Classical.byContradiction", "not_false", "not_not",
      "of_eq_true", "eq_true", "of_eq_false", "eq_false", "iff_true", "iff_false",
      "true", "false", "if_pos", "if_neg",
      "Quot.lift", "Quotient.mk", "Quotient.sound", "Quotient.lift",
      "Subtype.mk", "Sigma.mk", "PSigma.mk", "Prod.mk", "Prod.fst", "Prod.snd",
      "Sum.inl", "Sum.inr", "Option.none", "Option.some", "List.nil", "List.cons",
      "Nat.zero", "Nat.succ", "Fin.mk", "ULift.up", "PLift.up", "Unit.unit",
      // Core constructors used pervasively in patterns and terms
      "ite", "dite", "some", "none", "inl", "inr", "rec", "recOn", "casesOn",
      "noConfusion", "noConfusionType", "propext", "this",
  };
  if (builtins.find(name) != builtins.end()) return true;

  // Tactics are syntax, not references.  A few of these also exist as lemma
  // names, but a proof body naming e.g. `simp` or `field` is virtually always
  // the tactic; treating them as project dependencies creates false edges.
  static const std::set<std::string> tactics = {
      "simp", "simpa", "simp_all", "simp_rw", "dsimp", "rw", "erw", "rwa",
      "nth_rewrite", "nth_rw", "unfold", "unfold_projs", "fold", "change", "show",
      "exact", "exacts", "apply", "refine", "fapply", "eapply", "intro", "intros",
      "rintro", "obtain", "rcases", "cases", "induction", "fun_cases", "use", "choose",
      "constructor", "left", "right", "exfalso", "by_contra", "contrapose", "push_neg",
      "revert", "clear", "subst", "subst_vars", "subst_eqs", "assumption", "trivial",
      "decide", "native_decide", "contradiction", "omega", "lia", "linarith",
      "nlinarith", "polyrith", "positivity", "norm_num", "norm_cast", "push_cast",
      "exact_mod_cast", "field_simp", "field", "ring", "ring_nf", "gcongr",
      "monotonicity", "measurability", "continuity", "fun_prop", "aesop", "grind",
      "mod_cast", "bound", "interval_cases", "fin_cases", "split", "split_ifs",
      "lift", "peel", "generalize", "generalize_proofs", "rename", "rename_i",
      "replace", "rotate", "swap", "done", "skip", "fail", "guard_target", "guard_hyp",
      "trace_state", "ext", "ext1", "repeat", "all_goals", "any_goals", "try", "first",
      "focus", "iterate", "case", "next", "calc", "trans", "symm", "congr",
      "contextual", "linear_combination", "set", "let", "have", "suffices", "conv",
  };
  if (tactics.find(name) != tactics.end()) return true;

  // Syntax keywords that can leak into a body when a layout block is parsed
  // loosely; they are never references.
  static const std::set<std::string> keywords = {
      "by", "fun", "if", "then", "else", "match", "with", "do", "return", "from",
      "using", "only", "at", "generalizing", "hiding", "replacing", "in", "where",
      "end", "deriving", "mut", "partial", "unsafe", "private", "protected",
      "noncomputable", "scoped", "local", "instance", "class", "structure",
      "inductive", "theorem", "lemma", "def", "abbrev", "opaque", "axiom", "example",
      "namespace", "section", "open", "variable", "universe", "import", "set_option",
      "attribute", "macro", "syntax", "notation", "infix", "infixl", "infixr",
      "prefix", "postfix", "elab", "elab_rules", "command", "reducing", "rec",
  };
  return keywords.find(name) != keywords.end();
}

bool Test_LeanContainsKind(const AstNodeView& node, const std::string& kind) {
  if (node.Get_Kind() == kind) return true;
  const std::size_t count = node.Get_ChildCount();
  for (std::size_t index = 0; index < count; ++index) {
    if (Test_LeanContainsKind(node.Get_Child(index), kind)) return true;
  }
  return false;
}

}  // namespace postprover
