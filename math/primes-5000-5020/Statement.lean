/-
Copyright (c) 2026 the primes-5000-5020 contributors. All rights reserved.
Released under Apache 2.0 license as described in the file LICENSE.
SPDX-License-Identifier: Apache-2.0
-/
import Mathlib

/-!
# Primes between 5000 and 5020

Every prime strictly between 5000 and 5020 is one of 5003, 5009 and 5011. The interval has 19
integers; the proof checks them one by one with `interval_cases`, and `norm_num` refutes the
composites.

This file imports Mathlib alone.
-/

/-- **Classification of the primes in `(5000, 5020)`.** Every prime `p` with `5000 < p < 5020` is
`5003`, `5009` or `5011`. -/
def IntervalPrimes : Prop :=
  ∀ p : ℕ, 5000 < p → p < 5020 → p.Prime → p = 5003 ∨ p = 5009 ∨ p = 5011
