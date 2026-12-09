# The primes in (5000, 5020), in Lean 4

Research artifact. Not maintained and not accepting contributions.

This folder holds a Lean 4 proof that every prime strictly between 5000 and 5020 is one of 5003,
5009 and 5011. It is written in the same style and layout as the other artifacts in this workspace
(`grh-compact`, `vp-vnp`, `pythagoras`), and it builds on Mathlib. The proof uses only the axioms
`propext`, `Classical.choice` and `Quot.sound`.

## The theorem

`Statement.lean` fixes the statement in Mathlib's terms and imports only Mathlib:

- `IntervalPrimes`: for every `p : ℕ`, if `5000 < p`, `p < 5020` and `p.Prime`, then
  `p = 5003 ∨ p = 5009 ∨ p = 5011`.

`Solution.lean` proves it as `interval_primes`. The interval contains 19 integers, 5001 to 5019.
`interval_cases p` splits into these 19 cases. In each composite case, `norm_num at hp` derives a
contradiction from `hp : p.Prime`; in the three prime cases the goal is a numeral equality, which
`decide` closes. The composites in the interval include `5001 = 3 * 1667`, `5005 = 5 * 1001`,
`5017 = 29 * 173` and `5019 = 3 * 1673`.

To trust the result, read `Statement.lean` and the proof in `Solution.lean`.

## Build

The build needs Lean v4.33.1, set in `lean-toolchain`, and Mathlib at commit
0df444a360eaa60ab8c11dca51a86af692955474, set in `lakefile.toml` and `lake-manifest.json`. Run

    lake exe cache get
    lake build
    lake env lean scripts/PrintAxioms.lean

`lake build` builds `Statement` and `Solution`. The last command names the axioms of the theorem; no
axiom other than `propext`, `Classical.choice` and `Quot.sound` should appear.

This folder was written without a local Lean installation, so the build has not been run here. The
statement and proof follow standard Mathlib idioms; the first build will confirm them.

## Checks

`Challenge.lean` states the theorem with `sorry` in place of its proof, and `comparator.json` sets up
the tool [Comparator](https://github.com/leanprover/comparator), which compares it with
`Solution.lean` and checks the proof again with a second, independently written kernel, nanoda.
Nothing imports `Challenge.lean`, and `lake build` does not build it. To check it, run
`lake build Challenge`, then Comparator on this folder.

## Layout

- `Statement.lean`: the statement; imports only Mathlib.
- `Solution.lean`: the proof.
- `Challenge.lean`: the statement with `sorry`, for Comparator; not built by `lake build`.
- `scripts/PrintAxioms.lean`: prints the axioms of the theorem.
- `comparator.json`: the Comparator configuration.

## License

Apache 2.0; see `LICENSE` and `NOTICE`. The project depends on Mathlib (Apache 2.0), which it does
not include.
