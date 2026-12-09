/-
Copyright (c) 2026 the primes-5000-5020 contributors. All rights reserved.
Released under Apache 2.0 license as described in the file LICENSE.
SPDX-License-Identifier: Apache-2.0
-/
import Statement

/-!
# Proof of the classification

The interval contains 5001, ..., 5019. `interval_cases p` splits into these 19 cases. In the
composite cases `norm_num at hp` derives a contradiction from `hp : p.Prime`; in the three prime
cases `5003`, `5009` and `5011` the goal is a numeral equality, which `decide` closes.
-/

/-- Every prime in `(5000, 5020)` is `5003`, `5009` or `5011` (Theorem `IntervalPrimes`). -/
theorem interval_primes : IntervalPrimes := by
  intro p h₁ h₂ hp
  interval_cases p
  all_goals try norm_num at hp
  all_goals decide
