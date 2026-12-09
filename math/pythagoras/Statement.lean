/-
Copyright (c) 2026 the pythagoras contributors. All rights reserved.
Released under Apache 2.0 license as described in the file LICENSE.
SPDX-License-Identifier: Apache-2.0
-/
import Mathlib

/-!
# The Pythagorean theorem

A coordinate model of the Euclidean plane, and the Pythagorean theorem for a triangle `A B C`
with a right angle at `B`.

`distSq P Q` is the square of the Euclidean distance between `P` and `Q`, and `RightAngle A B C`
says that the vectors `B - A` and `C - B` have zero dot product. The proofs are in `Solution.lean`.

This file imports Mathlib alone.
-/

/-- A point of the Euclidean plane. -/
structure Point where
  x : ℝ
  y : ℝ

/-- The square of the Euclidean distance between two points. -/
def distSq (P Q : Point) : ℝ := (P.x - Q.x) ^ 2 + (P.y - Q.y) ^ 2

/-- The angle at `B` in the triangle `A B C` is right: the vectors `B - A` and `C - B` are
orthogonal. Degenerate triangles, for example with `A = B`, also satisfy this condition, and the
theorem below remains true for them. -/
def RightAngle (A B C : Point) : Prop :=
  (B.x - A.x) * (C.x - B.x) + (B.y - A.y) * (C.y - B.y) = 0

/-- **Pythagorean theorem.** If the angle at `B` in the triangle `A B C` is right, then
`AB ^ 2 + BC ^ 2 = AC ^ 2`. -/
def PythagorasTheorem : Prop :=
  ∀ A B C : Point, RightAngle A B C → distSq A B + distSq B C = distSq A C

/-- **Converse of the Pythagorean theorem.** If `AB ^ 2 + BC ^ 2 = AC ^ 2`, then the angle at
`B` is right. -/
def PythagorasConverse : Prop :=
  ∀ A B C : Point, distSq A B + distSq B C = distSq A C → RightAngle A B C
