# The Pythagorean theorem, in Lean 4

Research artifact. Not maintained and not accepting contributions.

This folder holds a Lean 4 statement and proof of the Pythagorean theorem, and of its converse, for
a right triangle in the Euclidean plane. It is written in the same style and layout as the other
artifacts in this workspace (`grh-compact`, `vp-vnp`), and it builds on Mathlib. The proof uses only
the axioms `propext`, `Classical.choice` and `Quot.sound`.

## Theorems

`Statement.lean` fixes the statements in Mathlib's terms: a point of the plane is a pair of reals,
`distSq P Q` is the square of the Euclidean distance, and `RightAngle A B C` says that the vectors
`B - A` and `C - B` are orthogonal. It imports only Mathlib. `Solution.lean` proves:

- `pythagoras`: if the angle at `B` in the triangle `A B C` is right, then
  `AB ^ 2 + BC ^ 2 = AC ^ 2`.
- `pythagoras_converse`: if `AB ^ 2 + BC ^ 2 = AC ^ 2`, then the angle at `B` is right.

Both proofs unfold the definitions and close the resulting polynomial identity with `nlinarith`.
To trust the result, read `Statement.lean` and the two proofs in `Solution.lean`.

## Build

The build needs Lean v4.33.1, set in `lean-toolchain`, and Mathlib at commit
0df444a360eaa60ab8c11dca51a86af692955474, set in `lakefile.toml` and `lake-manifest.json`. Run

    lake exe cache get
    lake build
    lake env lean scripts/PrintAxioms.lean

`lake build` builds `Statement` and `Solution`. The last command names the axioms of the two
theorems; no axiom other than `propext`, `Classical.choice` and `Quot.sound` should appear.

This folder was written without a local Lean installation, so the build has not been run here. The
statements and proofs follow standard Mathlib idioms; the first build will confirm them.

## Checks

`Challenge.lean` states the two theorems with `sorry` in place of their proofs, and `comparator.json`
sets up the tool [Comparator](https://github.com/leanprover/comparator), which compares them with
`Solution.lean` and checks the proofs again with a second, independently written kernel, nanoda.
Nothing imports `Challenge.lean`, and `lake build` does not build it. To check it, run
`lake build Challenge`, then Comparator on this folder.

## Layout

- `Statement.lean`: the definitions and the two statements; imports only Mathlib.
- `Solution.lean`: the proofs of both statements.
- `Challenge.lean`: the statements with `sorry`, for Comparator; not built by `lake build`.
- `scripts/PrintAxioms.lean`: prints the axioms of the two theorems.
- `comparator.json`: the Comparator configuration.

## License

Apache 2.0; see `LICENSE` and `NOTICE`. The project depends on Mathlib (Apache 2.0), which it does
not include.
