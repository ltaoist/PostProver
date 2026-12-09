/-
Copyright (c) 2026 the pythagoras contributors. All rights reserved.
Released under Apache 2.0 license as described in the file LICENSE.
SPDX-License-Identifier: Apache-2.0
-/
import Statement

/-!
# Proofs of the Pythagorean theorem and its converse

Both are one polynomial identity. Writing `u = B - A` and `v = C - B`, the right-angle condition
is `u · v = 0`, and

    |u + v| ^ 2 = |u| ^ 2 + 2 * (u · v) + |v| ^ 2,

which is exactly the difference of the two sides below. `nlinarith` closes the goal after the
definitions are unfolded.
-/

/-- The Pythagorean theorem (Theorem `PythagorasTheorem`). -/
theorem pythagoras : PythagorasTheorem := by
  intro A B C h
  unfold RightAngle at h
  unfold distSq
  nlinarith [h]

/-- The converse of the Pythagorean theorem (Theorem `PythagorasConverse`). -/
theorem pythagoras_converse : PythagorasConverse := by
  intro A B C h
  unfold distSq at h
  unfold RightAngle
  nlinarith [h]
